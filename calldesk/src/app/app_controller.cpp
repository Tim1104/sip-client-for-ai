// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/app_controller.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>

#include "app/about_info.h"
#include "autostart/launchd_autostart_platform.h"
#include "core/crypto.h"
#include "core/format.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/rules/config_rules.h"
#include "media/audio_bridge.h"
#include "transcription/summary_generator.h"
#include "updater/fs_update_platform.h"
#ifdef CALLDESK_HAVE_PJSIP
#include "sip/pjsip_engine.h"
#endif

namespace calldesk {

namespace {

// 无网络能力时的遥测 HTTP 桩（遥测未启用时不会被调用）
class OfflineRelayHttp : public telemetry::IRelayHttp {
public:
    telemetry::RelayHttpResponse post(const std::string&, const std::string&,
                                      const std::map<std::string, std::string>&) override {
        telemetry::RelayHttpResponse r;
        r.status = 0;
        r.error = "network";
        return r;
    }
    telemetry::RelayHttpResponse get(const std::string&,
                                     const std::map<std::string, std::string>&) override {
        telemetry::RelayHttpResponse r;
        r.status = 0;
        r.error = "network";
        return r;
    }
};

class OfflineMailSender : public mail::IMailSender {
public:
    mail::MailSendResult send(const mail::MailMessage&) override {
        return {false, "network", "未配置 SMTP 传输（离线模式）"};
    }
};

telemetry::RelayRuntimeInfo make_runtime() {
    telemetry::RelayRuntimeInfo r;
    const BuildInfo info = build_info();
    r.app_version = info.version;
#if defined(__APPLE__)
    r.platform = "darwin";
#elif defined(_WIN32)
    r.platform = "windows";
#else
    r.platform = "linux";
#endif
#if defined(__aarch64__) || defined(__arm64__)
    r.arch = "arm64";
#else
    r.arch = "x64";
#endif
    r.runtime_release = "qt";
    r.runtime_revision = info.build;
    return r;
}

std::unique_ptr<Keychain> ensure_keychain(std::unique_ptr<Keychain> k, const std::string& dir) {
    if (k) return k;
    return make_keychain(false, dir + "/keychain.dat");
}

std::unique_ptr<telemetry::IRelayHttp> ensure_http(std::unique_ptr<telemetry::IRelayHttp> h) {
    if (h) return h;
    return std::make_unique<OfflineRelayHttp>();
}

std::unique_ptr<mail::IMailSender> ensure_mail(std::unique_ptr<mail::IMailSender> m) {
    if (m) return m;
    return std::make_unique<OfflineMailSender>();
}

}  // namespace

AppController::AppController(AppPaths paths, AppDeps deps, bool demo_seed)
    : paths_(std::move(paths)),
      keychain_(ensure_keychain(std::move(deps.keychain), paths_.data_dir)),
      relay_http_(ensure_http(std::move(deps.relay_http))),
      mail_sender_(ensure_mail(std::move(deps.mail_sender))),
      db_(),
      settings_(db_),
      records_(db_),
      recordings_(db_),
      transcripts_(db_),
      contacts_(db_, &settings_),
      accounts_(db_, *keychain_),
      sip_engine_(),
      calls_(),
      ai_queue_(std::make_shared<ai::DeferredQueue>()),
      ai_(),
      media_(),
      mail_(db_, settings_, *keychain_, records_, transcripts_, *mail_sender_, clock_,
            build_info().version),
      relay_(db_, settings_, *keychain_, *relay_http_, clock_, make_runtime()),
      diag_(),
      pcap_(),
      install_root_(std::move(deps.install_root)),
      exec_path_(std::move(deps.exec_path)),
      demo_seed_(demo_seed) {
    ai_transport_factory_stored_ = deps.ai_transport_factory;
    // 真实 SMTP 传输按需读取设置与钥匙串中的授权码（Mock 忽略）
    mail_sender_->attach(settings_, *keychain_);

    // SIP 引擎：编入 PJSIP 时用真实引擎（PjsipEngine）；否则或初始化失败（或
    // CALLDESK_FORCE_MOCK_SIP=1 指定）时回退 MockSipEngine（离线演示/自动化测试）。
    bool using_real_sip = false;
    const char* force_mock_env = std::getenv("CALLDESK_FORCE_MOCK_SIP");
#ifdef CALLDESK_HAVE_PJSIP
    const bool force_mock = force_mock_env && std::string(force_mock_env) == "1";
    if (!force_mock) {
        auto real = std::make_unique<sip::PjsipEngine>();
        if (real->ready()) {
            real->tick(clock_.now_ms());
            sip_engine_ = std::move(real);
            using_real_sip = true;
            real_sip_ = true;
        } else {
            diag_.warn("sip", "PJSIP 初始化失败，回退 MockSipEngine", clock_.now_ms());
        }
    }
#else
    (void)force_mock_env;
#endif
    if (!using_real_sip) {
        auto mock = std::make_unique<sip::MockSipEngine>();
        mock->tick(clock_.now_ms());
        mock_sip_ = mock.get();
        sip_engine_ = std::move(mock);
    }

    calls_ = std::make_unique<CallManager>(*sip_engine_, records_, db_, &settings_, clock_);
    calls_->set_forward_listener(this);

    ai::AiController::TransportFactory factory = deps.ai_transport_factory;
    if (!factory) {
        factory = [this]() {
            return std::make_unique<ai::ScriptedAiTransport>(
                ai_queue_, "您好，这里是云栖客服中心，请问有什么可以帮您？");
        };
    }
    ai_ = std::make_unique<ai::AiController>(*calls_, settings_, *keychain_, contacts_, clock_,
                                             factory);
    ai_->set_ui_listener(this);
    ai_->set_ui_event_callback([this](const ai::AiUiEvent& ev) { handle_ai_event(ev); });
    ai_->set_downlink_audio_callback(
        [this](const std::vector<uint8_t>& pcm, int rate, int ch) { handle_ai_downlink(pcm, rate, ch); });
    ai_->set_audio_flush_callback([this]() { handle_ai_audio_flush(); });
    calls_->set_listener(ai_.get());
    calls_->set_ai_available(ai_->config_valid(nullptr));
    // 真实 SIP 引擎媒体 tap（16 kHz 单声道 PCM）：录音与 AI 音频桥的输入
    sip_engine_->set_audio_listener(this);
}

AppController::~AppController() {
    shutdown();
}

std::string AppController::recording_dir() const {
    if (const char* ov = std::getenv("CALLDESK_RECORDINGS_DIR"); ov && *ov) return ov;
    std::string dir = settings_.get_string("recording.dir", "");
    if (dir.empty()) dir = paths_.recordings_dir;
    return paths::expand_home(dir);
}

bool AppController::initialize(std::string* error) {
    std::error_code ec;
    std::filesystem::create_directories(paths_.data_dir, ec);
    std::filesystem::create_directories(paths_.logs_dir, ec);

    if (!db_.open((std::filesystem::path(paths_.data_dir) / "calldesk.db").string(), error)) {
        return false;
    }
    if (!db_.migrate(error)) return false;
    if (!settings_.load(error)) return false;

    // 启动恢复：遗留 in-progress 通话定稿为 interrupted / process_restart
    records_.recover_interrupted();

    // 录音配置与崩溃恢复
    media::RecordingConfig rcfg;
    rcfg.dir = recording_dir();
    std::filesystem::create_directories(rcfg.dir, ec);
    rcfg.sample_rate = 16000;
    rcfg.channels = 2;
    rcfg.format = media::parse_format(settings_.get_string("recording.format", "wav"));
    rcfg.mp3_bitrate_kbps = settings_.get_int("recording.mp3_bitrate_kbps", 64);
    media_ = std::make_unique<media::RecordingManager>(rcfg);
    for (const auto& rec : media_->recover_partials()) {
        recordings_.insert_recovered(rec, clock_.now_ms());
    }
    configure_audio_bridge();

    // 日志与抓包
    diagnostics::DiagConfig dcfg = diagnostics::DiagConfig::load(settings_);
    if (dcfg.dir.empty() || dcfg.dir == "logs") dcfg.dir = paths_.logs_dir;
    diag_.open(dcfg);
    diagnostics::PcapConfig pcfg;
    pcfg.dir = diag_pcap_dir();
    pcfg.nic = dcfg.nic;
    pcfg.max_file_mb = dcfg.size_mb > 0 ? dcfg.size_mb : 50;
    if (dcfg.sip_on && !pcap_.is_open()) {
        std::string perr;
        if (!pcap_.open(pcfg, &perr)) {
            diag_.warn("app", "SIP_PCAP_OPEN_FAILED " + perr, clock_.now_ms());
        }
    }

    // 首次启动示例数据（账户 / 联系人）
    if (demo_seed_) seed_demo_data();

    // 注册所有已启用线路
    for (const auto& acc : accounts_.list_all()) {
        std::string pw;
        if (acc.enabled) accounts_.password(acc.id, pw);
        sip_engine_->upsert_account(acc, pw);
    }
    apply_audio_settings();  // 音频设备选择（默认/已保存设备）

    // 遥测：活动提供者 + 策略
    relay_.set_activity_providers(
        [this]() { return sip_engine_->has_registered_account(); },
        [this]() { return calls_->has_active_call() ? 1 : 0; });
    apply_relay_policy();

    // 更新器（真实文件系统安装器；无安装目录时回退 Mock，供测试/无安装场景）
    update_host_owner_ = std::make_unique<updater::MockUpdateHost>();
    update_host_ = update_host_owner_.get();
    if (!install_root_.empty()) {
        update_platform_owner_ =
            std::make_unique<updater::FilesystemUpdatePlatform>(install_root_);
    } else {
        update_platform_owner_ = std::make_unique<updater::MockUpdatePlatform>();
    }
    update_platform_ = update_platform_owner_.get();
    updater::UpdateConfig ucfg;
    ucfg.base_url = settings_.get_string("telemetry.relay_base_url", "");
    std::string token;
    keychain_->get(keychain_key_from_ref(
                       settings_.get_string("telemetry.node_token_ref", "keychain://relay.node_token")),
                   token);
    ucfg.token = token;
#if defined(__APPLE__)
    ucfg.platform = "macos";
    ucfg.architecture = "arm64";
#elif defined(_WIN32)
    ucfg.platform = "windows";
    ucfg.architecture = "x64";
#else
    ucfg.platform = "linux";
    ucfg.architecture = "x64";
#endif
    ucfg.app_version = build_info().version;
    ucfg.artifact_dir = (std::filesystem::path(paths_.data_dir) / "updates").string();
    ucfg.journal_path = (std::filesystem::path(paths_.data_dir) / "updates" / "journal.sqlite").string();
    updater_ = std::make_unique<updater::UpdateEngine>(ucfg, *relay_http_, *update_host_, *update_platform_);
    updater_->initialize(clock_.now_ms());

    // 开机自启（PRD 6.10.4）：有可执行路径时装配真实 LaunchAgent 平台，否则回退 Mock（测试/无安装场景）。
    if (!exec_path_.empty()) {
        autostart_platform_ = std::make_unique<autostart::LaunchdAutostartPlatform>();
    } else {
        autostart_platform_ = std::make_unique<autostart::MockAutostartPlatform>();
    }
    apply_autostart_setting();

    initialized_ = true;
    emit_deployment_state();
    maybe_run_retention();
    return true;
}

void AppController::seed_demo_data() {
    if (accounts_.list_all().empty()) seed_default_accounts();
    if (contacts_.list(ContactQuery{}).empty()) seed_default_contacts();
}

void AppController::seed_default_accounts() {
    struct Seed {
        const char* name;
        const char* type;
        const char* display;
        const char* user;
        const char* pass;
        const char* domain;
        const char* server;
        bool enabled;
        bool is_default;
        bool ai_auto;
    };
    const Seed seeds[] = {
        {"上海 PBX 分机 8001", "pbx", "林晓雨", "8001", "demo-pbx-8001", "pbx.yunqi.example.com",
         "sip:pbx.yunqi.example.com:5060", true, true, false},
        {"400 运营商 Trunk A", "trunk", "云栖客服中心", "4008001234", "demo-trunk-a",
         "trunk.yunqi.example.com", "sip:trunk.yunqi.example.com:5060", true, false, true},
        {"深圳备用 Trunk B", "trunk", "云栖客服中心", "4008005678", "demo-trunk-b",
         "trunk-sz.yunqi.example.com", "sip:trunk-sz.yunqi.example.com:5060", false, false, false},
    };
    for (const auto& s : seeds) {
        sip::Account acc;
        acc.name = s.name;
        acc.type = s.type;
        acc.display = s.display;
        acc.username = s.user;
        acc.domain = s.domain;
        acc.server = s.server;
        acc.enabled = s.enabled;
        acc.is_default_outbound = s.is_default;
        acc.ai_auto_receive = s.ai_auto;
        acc.reg_expires = 300;
        acc.keepalive = 30;
        std::string err;
        accounts_.save(acc, s.pass, &err);
    }
    // 在没有「默认外呼」的情况下把第一条启用线路设为默认
    if (accounts_.default_outbound_id().empty()) {
        for (const auto& a : accounts_.list_all()) {
            if (a.enabled) {
                accounts_.set_default_outbound(a.id, nullptr);
                break;
            }
        }
    }
}

void AppController::seed_default_contacts() {
    struct Seed {
        const char* name;
        const char* number;
        const char* type;
        const char* company;
        const char* ext;
        const char* group;
        bool whitelist;
        bool handover;
        const char* tags;
    };
    const Seed seeds[] = {
        {"陈昱", "13800135621", "vip", "云栖科技", "", "", true, false, "金卡客户"},
        {"周晚晴", "13922408817", "customer", "星海贸易", "", "", false, false, "老客户"},
        {"李明轩", "18655093021", "customer", "明轩设计", "", "", false, false, ""},
        {"吴思琪", "13611223344", "vip", "云栖科技", "", "", false, false, "VIP"},
        {"赵一诺", "13788912046", "customer", "一诺传媒", "", "", false, false, ""},
        {"王蕾", "8002", "colleague", "", "8002", "客服二组", false, true, ""},
        {"张弛", "8003", "colleague", "", "8003", "客服一组", false, false, ""},
    };
    for (const auto& s : seeds) {
        Contact c;
        c.name = s.name;
        c.number = s.number;
        c.type = s.type;
        c.company = s.company;
        c.ext = s.ext;
        c.group_name = s.group;
        c.ai_whitelist = s.whitelist;
        c.ai_handover = s.handover;
        std::string tags = s.tags;
        if (!tags.empty()) c.tags.push_back(tags);
        contacts_.save(c, nullptr);
    }
}

void AppController::shutdown() {
    if (!initialized_) return;
    initialized_ = false;
    if (ai_) ai_->shutdown();
    if (updater_) {
        updater_.reset();
    }
    update_host_owner_.reset();
    update_platform_owner_.reset();
    update_host_ = nullptr;
    update_platform_ = nullptr;
    relay_.shutdown();
    diag_.close();
    pcap_.close();
}

void AppController::toast(const std::string& text, bool is_error) {
    if (text.empty()) return;
    diag_.log(is_error ? diagnostics::LogLevel::Warn : diagnostics::LogLevel::Info, "app", text,
              clock_.now_ms());
    if (listener_) listener_->on_toast(text, is_error);
}

void AppController::tick() {
    if (!initialized_) return;
    const int64_t now = clock_.now_ms();
    if (mock_sip_) mock_sip_->tick(now);
    calls_->tick(now);
    ai_->tick(now);
    if (ai_queue_) ai_queue_->pump();

    // 媒体音频桥：真实 tap → 录音双声道 / AI 上行 / AI 下行注入 / 保持静音占位
    pump_audio(now);

    // AI 测试连接
    if (ai_test_state_ == AiTestState::Running && ai_test_session_) {
        ai_test_session_->tick(now);
        ai_test_elapsed_ms_ = static_cast<int>(now - ai_test_started_ms_);
        if (ai_queue_) ai_queue_->pump();
        if (ai_test_session_->state() == ai::AiSessionState::Active) {
            const int elapsed = std::max(1, ai_test_elapsed_ms_);
            ai_test_elapsed_ms_ = elapsed;
            ai_test_bot_ready_missing_ = ai_test_session_->backend_connect_ms() < 0;
            ai_test_session_->set_listener(nullptr);
            ai_test_session_->close(1000);
            ai_test_session_.reset();
            ai_test_transport_.reset();
            ai_test_state_ = AiTestState::Succeeded;
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(elapsed) / 1000.0);
            ai_test_message_ = std::string("测试连接成功（握手 ") + buf + "s）" +
                               (ai_test_bot_ready_missing_
                                    ? "，未收到 bot-ready，已按可用处理，空闲状态已自动断开"
                                    : "，空闲状态已自动断开");
        } else if (ai_test_session_->state() == ai::AiSessionState::Closed ||
                   ai_test_session_->state() == ai::AiSessionState::Idle) {
            const std::string reason =
                ai_test_listener_ ? ai_test_listener_->failure : std::string("connect_failed");
            const int close_code = ai_test_session_->last_close_code();
            const std::string close_reason = ai_test_session_->last_close_reason();
            ai_test_session_.reset();
            ai_test_transport_.reset();
            ai_test_state_ = AiTestState::Failed;
            std::string lower;
            lower.reserve(close_reason.size());
            for (char c : close_reason)
                lower.push_back(static_cast<char>((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c));
            const bool auth_close =
                close_code == 401 || close_code == 403 || close_code == 4001 || close_code == 4003 ||
                lower.find("authentication") != std::string::npos ||
                lower.find("unauthorized") != std::string::npos ||
                lower.find("api key") != std::string::npos ||
                lower.find("forbidden") != std::string::npos;
            if (reason == "connect_failed") {
                if (auth_close) {
                    ai_test_message_ = "测试连接失败：鉴权失败（" +
                                       (close_code > 0 ? std::to_string(close_code) + " " : "") +
                                       (close_reason.empty() ? std::string("401/403")
                                                             : close_reason) +
                                       "），请检查 API Key";
                } else if (close_code >= 4000 && !close_reason.empty()) {
                    ai_test_message_ = "测试连接失败：服务端拒绝（" + std::to_string(close_code) +
                                       "：" + close_reason + "）";
                } else if (!close_reason.empty()) {
                    ai_test_message_ = "测试连接失败：网络不可达或 TLS 握手失败（" + close_reason + "）";
                } else {
                    ai_test_message_ = "测试连接失败：网络不可达或 TLS 握手失败";
                }
            } else if (reason == "unauthorized")
                ai_test_message_ = "测试连接失败：鉴权失败（401/403），请检查 API Key";
            else if (reason == "timeout")
                ai_test_message_ = "测试连接失败：连接超时";
            else
                ai_test_message_ = "测试连接失败：协议错误（" + reason + "）";
        } else if (ai_test_elapsed_ms_ > 30000) {
            ai_test_session_.reset();
            ai_test_transport_.reset();
            ai_test_state_ = AiTestState::Failed;
            ai_test_message_ = "测试连接失败：连接超时（30 秒）";
        }
    }

    // 遥测：仅在启用时推进（间隔定时在服务内）
    if (relay_.enabled()) {
        ensure_relay_running();
        relay_.tick(now);
    } else if (relay_started_) {
        relay_.shutdown();
        relay_started_ = false;
    }
    if (relay_.enabled() && now - last_relay_policy_sync_ms_ >= 5000) {
        last_relay_policy_sync_ms_ = now;
        apply_relay_policy();
    }

    // 更新器：仅当遥测/更新源配置且允许更新时轮询
    if (updater_ && update_host_) {
        update_host_->active = calls_->has_active_call() ? 1 : 0;
        if (relay_.enabled() && settings_.get_bool("telemetry.allow_remote_update", true)) {
            updater_->tick(now);
        }
    }

    // 每日 03:00 留存清理
    maybe_run_retention();
    // 清理过期 outbox 终态
    if (relay_.enabled() && (now % 3600000) < 60) relay_.cleanup_outbox(now);

    // 邮件队列处理：发送待发送/待重试的通话记录邮件（测试邮件走独立同步路径）
    mail_.tick(now);
}

void AppController::ensure_relay_running() {
    if (!relay_started_) {
        relay_.start(clock_.now_ms());
        relay_started_ = true;
    }
}

void AppController::apply_relay_policy() {
    ai::TransferPolicy p;
    p.min_len = relay_.policy_min_len();
    p.max_len = relay_.policy_max_len();
    auto split_ranges = [](const std::string& s) {
        std::vector<std::string> out;
        std::string cur;
        for (char c : s) {
            if (c == ',') {
                if (!cur.empty()) out.push_back(cur);
                cur.clear();
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) out.push_back(cur);
        return out;
    };
    p.allowed = split_ranges(relay_.policy_allowed_ranges());
    p.blocked = split_ranges(relay_.policy_blocked_ranges());
    ai_->set_transfer_policy(p);

    // manifest 的 transfer_extension 若在候选中 → 默认转人工目标。
    // 仅在用户尚未手动改过默认目标（仍为内置队列 8005 或为空）时才应用，
    // 避免每 5 秒的定时同步覆盖用户手动选择的分机/联系人。
    const std::string te = relay_.policy_transfer_extension();
    if (!te.empty()) {
        const std::string cur = settings_.get_string("ai.handover_target");
        const bool user_untouched = cur.empty() || cur == kBuiltinQueueExt;
        if (user_untouched && cur != te) {
            for (const auto& t : contacts_.handover_targets()) {
                if (t.ext == te) {
                    settings_.set("ai.handover_target", Json(te));
                    break;
                }
            }
        }
    }
}

void AppController::emit_deployment_state() {
    telemetry::DeploymentBaseline b;
    const BuildInfo info = build_info();
    b.app_version = info.version;
    b.runtime_release = "qt";
    b.runtime_revision = info.build;
#if defined(__aarch64__) || defined(__arm64__)
    const char* machine_arch = "arm64";
#else
    const char* machine_arch = "x86_64";
#endif
#if defined(__APPLE__)
    b.platform = std::string("darwin/") + machine_arch;
#elif defined(_WIN32)
    b.platform = std::string("win32/") + machine_arch;
#else
    b.platform = std::string("linux/") + machine_arch;
#endif
    b.provider_api_available = ai_->config_valid(nullptr);
    b.settings_baseline = telemetry::default_settings_baseline(ai_agent_id());
    const telemetry::RelayRuntimeInfo rt = relay_.runtime();
    b.relay_baseline = telemetry::relay_baseline(
        settings_.get_int("telemetry.heartbeat_interval_sec", 30),
        settings_.get_int("telemetry.report_interval_sec", 60), true);
    (void)rt;
    relay_.emit_deployment_state(b, clock_.now_ms());
    last_deployment_emit_ms_ = clock_.now_ms();
}

std::string AppController::ai_agent_id() const {
    return settings_.get_string("ai.agent_id", "");
}

void AppController::maybe_run_retention() {
    if (!initialized_) return;
    const int64_t now = clock_.now_ms();
    const CivilTime t = civil_from_ms_local(now);
    const std::string day = date_compact(now, true);
    if (t.hour < 3 || last_retention_day_ == day) return;
    last_retention_day_ = day;
    if (!settings_.get_bool("recording.auto_clean", true)) return;
    if (!media_) return;
    const auto report = recordings_.run_retention(
        now, RecordingRepository::default_trash_dir(media_->config().dir), 7);
    if (!report.moved_to_trash.empty() || !report.purged.empty()) {
        diag_.info("app", "retention moved=" + std::to_string(report.moved_to_trash.size()) +
                              " purged=" + std::to_string(report.purged.size()), now);
    }
}

// ---------------- 操作入口 ----------------

bool AppController::dial(const std::string& account_id, const std::string& number,
                         std::string* error) {
    std::string err;
    if (!calls_->dial(account_id, number, &err)) {
        if (error) *error = err;
        toast(err.empty() ? "呼叫失败" : err, true);
        return false;
    }
    return true;
}

bool AppController::toggle_mute() {
    if (!calls_->has_active_call()) return false;
    const bool muted = calls_->snapshot().muted;
    calls_->set_mute(!muted);
    toast(!muted ? "麦克风已静音" : "已取消静音");
    return true;
}

bool AppController::toggle_hold() {
    if (!calls_->has_active_call()) return false;
    const bool held = calls_->snapshot().held;
    calls_->set_hold(!held);
    toast(!held ? "通话已保持，客户正在等待" : "已恢复通话");
    return true;
}

bool AppController::toggle_record() {
    if (!calls_->has_active_call()) return false;
    const bool on = calls_->snapshot().recording;
    calls_->set_recording(!on);
    toast(!on ? "已恢复录音与转写" : "录音已暂停，转写同步暂停");
    return true;
}

bool AppController::hangup() {
    if (!calls_->has_active_call()) return false;
    std::string err;
    if (!calls_->hangup(&err)) {
        toast(err.empty() ? "挂断失败" : err, true);
        return false;
    }
    return true;
}

bool AppController::toggle_ai_takeover() {
    const CallSnapshot snap = calls_->snapshot();
    if (!snap.active) return false;
    if (!snap.ai_active) {
        std::string err;
        if (!ai_->start_ai_on_current_call(&err)) {
            toast(err.empty() ? "AI 接管失败" : err, true);
            return false;
        }
        toast(snap.ws_connected ? "已切换为 AI 接管当前通话"
                                : "已按需建立 AI WebSocket 连接，并切换为 AI 接管");
        return true;
    }
    ai_->take_over_by_human();
    return true;
}

bool AppController::barge_in() {
    const CallSnapshot snap = calls_->snapshot();
    if (!snap.active || !snap.ai_active || !snap.ws_connected) return false;
    ai_->cancel_response();
    toast("已打断 AI 播报，转入聆听");
    return true;
}

bool AppController::answer_incoming(bool ai_mode) {
    std::string err;
    if (!calls_->answer_incoming(ai_mode, &err)) {
        toast(err.empty() ? "接听失败" : err, true);
        return false;
    }
    return true;
}

bool AppController::reject_incoming() {
    std::string err;
    if (!calls_->reject_incoming(&err)) {
        toast(err.empty() ? "拒接失败" : err, true);
        return false;
    }
    return true;
}

bool AppController::blind_transfer(const std::string& target, std::string* error) {
    std::string err;
    if (!calls_->blind_transfer(target, &err)) {
        if (error) *error = err;
        toast(err.empty() ? "转接失败，通话已恢复" : err, true);
        return false;
    }
    return true;
}

bool AppController::start_attended_transfer(const std::string& target, std::string* error) {
    std::string err;
    if (!calls_->start_attended_transfer(target, &err)) {
        if (error) *error = err;
        toast(err.empty() ? "咨询呼叫失败" : err, true);
        return false;
    }
    return true;
}

bool AppController::complete_attended_transfer(std::string* error) {
    std::string err;
    if (!calls_->complete_attended_transfer(&err)) {
        if (error) *error = err;
        return false;
    }
    return true;
}

bool AppController::cancel_attended_transfer(std::string* error) {
    std::string err;
    if (!calls_->cancel_attended_transfer(&err)) {
        if (error) *error = err;
        return false;
    }
    return true;
}

bool AppController::send_dtmf(const std::string& digits) {
    const CallSnapshot snap = calls_->snapshot();
    if (!snap.active || snap.state != sip::CallState::Connected) {
        toast("当前未接通，无法发送按键", true);
        return false;
    }
    if (!sip::is_valid_dtmf_digits(digits)) {
        toast("按键仅支持 0-9 * # A-D，最多 32 位", true);
        return false;
    }
    if (!sip_engine_->send_dtmf(snap.call_id, digits)) {
        diag_.warn("sip", "DTMF_SEND_FAILED call_id=" + snap.call_id, clock_.now_ms());
        toast("按键发送失败", true);
        return false;
    }
    diag_.info("sip", "DTMF_SENT count=" + std::to_string(digits.size()), clock_.now_ms());
    return true;
}

void AppController::apply_audio_settings() {
    const std::string in = settings_.get_string("audio.input", "default");
    const std::string out = settings_.get_string("audio.output", "default");
    std::string err;
    if (sip_engine_->apply_audio_devices(in, out, &err)) return;
    // 设备不存在（如已拔出）或引擎不支持：回退系统默认并提示
    if (err.empty() || err == "当前 SIP 引擎不支持设备选择") return;
    std::string fallback_err;
    sip_engine_->apply_audio_devices("default", "default", &fallback_err);
    diag_.warn("app", "AUDIO_DEVICE_APPLY_FAILED " + err, clock_.now_ms());
    if (initialized_) toast("音频设备不可用，已回退系统默认：" + err, true);
}

std::string AppController::diag_dir() const {
    std::string dir = diag_.config().dir;
    if (dir.empty() || dir == "logs") dir = paths_.logs_dir;
    return dir;
}

std::string AppController::diag_pcap_dir() const {
    return (std::filesystem::path(diag_dir()) / "pcap").string();
}

diagnostics::BundleResult AppController::export_diag_bundle(diagnostics::BundleRequest req) {
    const int64_t now = clock_.now_ms();
    const BuildInfo info = build_info();
    if (req.diag_dir.empty()) req.diag_dir = diag_dir();
    if (req.pcap_dir.empty()) req.pcap_dir = diag_pcap_dir();
    if (req.now_ms <= 0) req.now_ms = now;
    if (req.app_version.empty()) req.app_version = info.version;
    if (req.build.empty()) req.build = info.build;
    if (req.platform.empty()) {
#if defined(__APPLE__)
        req.platform = "macos";
#elif defined(_WIN32)
        req.platform = "windows";
#else
        req.platform = "linux";
#endif
    }
    if (req.arch.empty()) {
#if defined(__aarch64__) || defined(__arm64__)
        req.arch = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
        req.arch = "x64";
#else
        req.arch = "x86";
#endif
    }
    if (req.node_name.empty()) {
        req.node_name = settings_.get_string("telemetry.node_label", "");
    }
    if (req.instance_id.empty()) {
        req.instance_id = relay_.stats(now).instance_id;
    }
    if (!req.settings_snapshot.is_object()) req.settings_snapshot = settings_.root();
    req.sip_capture_on = settings_.get_bool("diag.sip_capture", false);
    req.debug_log_on = settings_.get_bool("diag.debug_log", false);
    const size_t kRecentCap = 20000;
    if (req.recent_entries.empty()) {
        req.recent_entries = diag_.recent_entries(kRecentCap);
    }
    diagnostics::BundleResult res = diagnostics::build_diag_bundle(req);
    if (res.ok) {
        diag_.info("app",
                   "DIAG_BUNDLE_EXPORTED reason=" + req.reason + " file=" + res.zip_name +
                       " bytes=" + std::to_string(res.size_bytes) +
                       " logs=" + std::to_string(res.log_files) +
                       " pcap_packets=" + std::to_string(res.pcap_packets) +
                       " ai_events=" + std::to_string(res.ai_events),
                   now);
    } else {
        diag_.warn("app", "DIAG_BUNDLE_FAILED reason=" + req.reason + " error=" + res.error, now);
    }
    return res;
}

bool AppController::save_account(sip::Account& acc, const std::string& password,
                                 std::string* error) {
    std::string err;
    if (!accounts_.save(acc, password, &err)) {
        if (error) *error = err;
        return false;
    }
    std::string pw;
    if (acc.enabled) accounts_.password(acc.id, pw);
    sip_engine_->upsert_account(acc, pw);
    emit_deployment_state();
    return true;
}

bool AppController::remove_account(const std::string& id, std::string* error) {
    std::string err;
    if (!accounts_.remove(id, &err)) {
        if (error) *error = err;
        return false;
    }
    sip_engine_->remove_account(id);
    return true;
}

bool AppController::set_default_account(const std::string& id, std::string* error) {
    std::string err;
    if (!accounts_.set_default_outbound(id, &err)) {
        if (error) *error = err;
        return false;
    }
    return true;
}

bool AppController::set_account_enabled(const std::string& id, bool enabled, std::string* error) {
    sip::Account acc;
    if (!accounts_.get(id, acc)) {
        if (error) *error = "线路不存在";
        return false;
    }
    acc.enabled = enabled;
    return save_account(acc, "", error);
}

void AppController::on_settings_changed(const std::string& section) {
    if (section == "telemetry") {
        if (relay_.enabled()) {
            relay_.shutdown();
            relay_started_ = false;
            ensure_relay_running();
        } else if (relay_started_) {
            relay_.shutdown();
            relay_started_ = false;
        }
        emit_deployment_state();
    } else if (section == "diag") {
        diagnostics::DiagConfig cfg = diagnostics::DiagConfig::load(settings_);
        if (cfg.dir.empty() || cfg.dir == "logs") cfg.dir = paths_.logs_dir;
        diag_.set_config(cfg);
        if (cfg.sip_on && !pcap_.is_open()) {
            diagnostics::PcapConfig pcfg;
            pcfg.dir = diag_pcap_dir();
            pcfg.nic = cfg.nic;
            pcfg.max_file_mb = cfg.size_mb > 0 ? cfg.size_mb : 50;
            std::string perr;
            if (!pcap_.open(pcfg, &perr)) {
                diag_.warn("app", "SIP_PCAP_OPEN_FAILED " + perr, clock_.now_ms());
            }
        } else if (!cfg.sip_on && pcap_.is_open()) {
            pcap_.close();
        }
    } else if (section == "ai") {
        calls_->set_ai_available(ai_->config_valid(nullptr));
        configure_audio_bridge();
        emit_deployment_state();
    } else if (section == "audio") {
        apply_audio_settings();
    } else if (section == "general") {
        apply_autostart_setting();
    }
    if (listener_) listener_->on_changed();
}

void AppController::apply_autostart_setting() {
    if (!autostart_platform_) return;
    const bool want = settings_.get_bool("general.launch_at_login", true);
    if (want) {
        if (autostart_platform_->is_enabled()) return;
        std::string reason;
        if (!autostart_platform_->enable(exec_path_, &reason)) {
            diag_.warn("app", "AUTOSTART_ENABLE_FAILED " + reason, clock_.now_ms());
        }
    } else {
        std::string reason;
        autostart_platform_->disable(&reason);
    }
}

bool AppController::telemetry_report_now(bool* authorized_out) {
    if (authorized_out) *authorized_out = true;
    if (!relay_.enabled()) return false;
    ensure_relay_running();
    const int64_t now = clock_.now_ms();
    relay_.heartbeat_now(now);
    relay_.drain_events_now(now);
    const telemetry::RelayStats st = relay_.stats(now);
    if (authorized_out) *authorized_out = st.heartbeat_error != "unauthorized";
    return st.heartbeat_error.empty();
}

bool AppController::recording_active_for_call(const std::string& call_id) const {
    return media_ && media_->is_recording(call_id);
}

void AppController::begin_ai_test() {
    ai_test_state_ = AiTestState::Idle;
    ai_test_message_.clear();
    ai_test_elapsed_ms_ = 0;
    ai_test_bot_ready_missing_ = false;
    ai_test_started_ms_ = clock_.now_ms();
    // 校验（与保存共用顺序）
    const std::string endpoint = rules::trim(settings_.get_string("ai.endpoint"));
    const std::string agent = rules::trim(settings_.get_string("ai.agent_id"));
    std::string key;
    keychain_->get(keychain_key_from_ref(settings_.get_string("ai.api_key_ref", "keychain://ai.api_key")),
                   key);
    std::string err;
    const rules::Validation v = rules::validate_ai_connection(endpoint, agent, key);
    if (!v.ok) err = v.message;
    if (!err.empty()) {
        ai_test_state_ = AiTestState::Failed;
        ai_test_message_ = "测试连接失败：" + err;
        return;
    }
    auto factory = ai_transport_factory_stored_;
    if (!factory) {
        ai_test_transport_ = std::make_unique<ai::ScriptedAiTransport>(
            ai_queue_, settings_.get_string("ai.welcome", "您好，请问有什么可以帮您？"));
    } else {
        ai_test_transport_ = factory();
    }
    ai::AiSessionConfig cfg;
    cfg.endpoint = endpoint;
    cfg.agent_id = agent;
    cfg.api_key = key;
    cfg.sample_rate_to_server = settings_.get_int("ai.sample_rate_up", 16000);
    cfg.sample_rate_from_server = settings_.get_int("ai.sample_rate_down", 8000);
    cfg.call_id = uuid_v4();
    cfg.caller_number = "test";
    cfg.timeout_to_human_sec = 0;
    cfg.ws_reconnect_max = 0;
    ai_test_listener_ = std::make_unique<TestListener>();
    ai_test_session_ = std::make_unique<ai::AiSession>(*ai_test_transport_, clock_, cfg);
    ai_test_session_->set_listener(ai_test_listener_.get());
    ai_test_transport_->set_listener(ai_test_session_.get());
    ai_test_state_ = AiTestState::Running;
    std::string open_err;
    if (!ai_test_session_->open(&open_err)) {
        ai_test_session_.reset();
        ai_test_transport_.reset();
        ai_test_state_ = AiTestState::Failed;
        ai_test_message_ = "测试连接失败：" + (open_err.empty() ? std::string("无法建立连接") : open_err);
    }
}

bool AppController::simulate_incoming(const std::string& from) {
    if (!mock_sip_ || calls_->has_active_call()) return false;
    std::string acc_id = accounts_.default_outbound_id();
    if (acc_id.empty()) {
        for (const auto& a : accounts_.list_all()) {
            if (a.enabled) {
                acc_id = a.id;
                break;
            }
        }
    }
    if (acc_id.empty()) return false;
    const std::string id = mock_sip_->incoming_call(acc_id, from, "8001");
    return !id.empty();
}

// ---------------- AI 事件 ----------------

void AppController::handle_ai_event(const ai::AiUiEvent& ev) {
    const int64_t now = clock_.now_ms();
    switch (ev.type) {
        case ai::AiUiEventType::StateChanged: {
            const std::string s = ai::to_string(ev.state);
            if (s != last_ai_state_) {
                last_ai_state_ = s;
                diag_.info("ai", "session state=" + s, now);
            }
            if (ev.state == ai::AiSessionState::Closed || ev.state == ai::AiSessionState::Idle) {
                partial_open_ = false;
            }
            break;
        }
        case ai::AiUiEventType::Ready:
            diag_.info("ai", "session ready", now);
            break;
        case ai::AiUiEventType::Transcript: {
            if (ev.text.empty()) break;
            const double offset = tracked_connected_at_ > 0
                                      ? static_cast<double>(now - tracked_connected_at_) / 1000.0
                                      : 0.0;
            if (!ev.is_final) {
                if (partial_open_ && partial_speaker_ == ev.speaker && !segments_.empty()) {
                    segments_.back().text = ev.text;
                } else {
                    TranscriptSegment seg;
                    seg.t = offset < 0 ? 0 : offset;
                    seg.speaker = ev.speaker;
                    seg.text = ev.text;
                    segments_.push_back(seg);
                    partial_open_ = true;
                    partial_speaker_ = ev.speaker;
                }
            } else {
                // 与上一条 final 完全相同（同 speaker + 同文本）则跳过，避免服务端重复下发导致转写重复
                if (!segments_.empty() && segments_.back().speaker == ev.speaker &&
                    segments_.back().text == ev.text) {
                    partial_open_ = false;
                    break;
                }
                if (partial_open_ && partial_speaker_ == ev.speaker && !segments_.empty() &&
                    segments_.back().text.size() <= ev.text.size() &&
                    ev.text.compare(0, segments_.back().text.size(), segments_.back().text) == 0) {
                    segments_.back().text = ev.text;
                } else {
                    TranscriptSegment seg;
                    seg.t = offset < 0 ? 0 : offset;
                    seg.speaker = ev.speaker;
                    seg.text = ev.text;
                    segments_.push_back(seg);
                }
                partial_open_ = false;
            }
            insight_text_ = generate_insight_text(segments_);
            break;
        }
        case ai::AiUiEventType::BotText:
            break;
        case ai::AiUiEventType::ToolResult:
            diag_.info("ai", "tool " + ev.tool_name + " result=" + ev.payload.dump(), now);
            break;
        case ai::AiUiEventType::BargeIn:
            break;
        case ai::AiUiEventType::Failed:
            diag_.warn("ai", "session failed reason=" + ev.error, now);
            break;
        case ai::AiUiEventType::Latency:
            ai_latency_ms_ = ev.latency_ms;
            break;
    }
    if (listener_) listener_->on_changed();
}

// ---------------- 通话生命周期 ----------------

void AppController::start_auto_recording(const CallSnapshot& snapshot) {
    if (!media_ || !calls_ || tracked_record_id_.empty()) return;
    if (media_->is_recording(snapshot.call_id)) return;
    // 内线通话同样录音（历史约定「内线不录音」已放宽：测试/审计场景需要保留内线录音与转写）
    std::string err;
    const std::string rid = media_->start(snapshot.call_id, tracked_record_id_, clock_.now_ms(), &err);
    if (rid.empty()) {
        diag_.warn("app", "REC_FAILED " + err, clock_.now_ms());
        return;
    }
    last_audio_append_ms_ = clock_.now_ms();
    calls_->set_recording(true);
    diag_.info("app", "recording started " + rid, clock_.now_ms());
}

void AppController::on_call_changed(const CallSnapshot& snapshot) {
    if (snapshot.active) {
        if (!call_tracked_ || tracked_call_id_ != snapshot.call_id) {
            call_tracked_ = true;
            tracked_call_id_ = snapshot.call_id;
            tracked_record_id_ = snapshot.record_id.empty() ? snapshot.call_id : snapshot.record_id;
            tracked_connected_at_ = snapshot.connected_at_ms;
            segments_.clear();
            partial_open_ = false;
            insight_text_.clear();
            ai_latency_ms_ = 0;
            const CallRecord& rec = calls_->current_record();
            tracked_record_id_ = rec.id.empty() ? snapshot.call_id : rec.id;
            audio_bridge_.reset();
            last_audio_append_ms_ = clock_.now_ms();
            audio_append_error_logged_ = false;
            tracked_ai_active_ = false;
        }
        // AI 接管状态变化：抑制/恢复本地上行；退出 AI 接管或离开接通态时停止 AI 播报并清队列
        if (snapshot.ai_active != tracked_ai_active_) {
            tracked_ai_active_ = snapshot.ai_active;
            sip_engine_->set_uplink_suppressed(snapshot.call_id, snapshot.ai_active);
            if (!snapshot.ai_active) {
                audio_bridge_.flush_ai();
                sip_engine_->flush_remote_audio(snapshot.call_id);
            }
        }
        if (snapshot.state != sip::CallState::Connected) {
            audio_bridge_.discard_pending();
            sip_engine_->flush_remote_audio(snapshot.call_id);
        }
        if (snapshot.state == sip::CallState::Connected) {
            if (tracked_connected_at_ == 0) tracked_connected_at_ = snapshot.connected_at_ms;
            const bool auto_rec = settings_.get_bool("recording.auto", true);
            if (auto_rec && !snapshot.recording && !media_->is_recording(snapshot.call_id)) {
                start_auto_recording(snapshot);
            } else if (snapshot.recording && !media_->is_recording(snapshot.call_id)) {
                start_auto_recording(snapshot);
            } else if (media_->is_recording(snapshot.call_id)) {
                const bool paused = media_->is_paused(snapshot.call_id);
                if (snapshot.recording && paused) media_->set_paused(snapshot.call_id, false);
                if (!snapshot.recording && !paused) media_->set_paused(snapshot.call_id, true);
            }
        }
    } else if (call_tracked_ && tracked_call_id_ != snapshot.call_id) {
        call_tracked_ = false;
    }
    if (listener_) listener_->on_changed();
}

void AppController::on_incoming_call(const CallSnapshot& snapshot) {
    if (listener_) {
        listener_->on_changed();
        listener_->on_incoming(snapshot);
    }
}

// ---------------- 媒体音频桥 ----------------

media::AudioBridgeConfig AppController::bridge_config() const {
    media::AudioBridgeConfig cfg;
    cfg.call_rate = 16000;  // pjmedia 会议桥时钟与录音采样率
    cfg.ai_up_rate = settings_.get_int("ai.sample_rate_up", 16000);
    cfg.ai_down_rate = settings_.get_int("ai.sample_rate_down", 8000);
    cfg.frame_ms = settings_.get_int("ai.frame_ms", 20);
    return cfg;
}

void AppController::configure_audio_bridge() { audio_bridge_.configure(bridge_config()); }

void AppController::on_sip_capture_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
    if (!call_tracked_ || call_id != tracked_call_id_) return;
    audio_bridge_.on_capture(pcm, samples);
}

void AppController::on_sip_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
    if (!call_tracked_ || call_id != tracked_call_id_) return;
    audio_bridge_.on_remote(pcm, samples);
}

void AppController::handle_ai_downlink(const std::vector<uint8_t>& pcm, int sample_rate, int channels) {
    if (!calls_ || !calls_->has_active_call()) return;
    const CallSnapshot snap = calls_->snapshot();
    if (!snap.ai_active || snap.state != sip::CallState::Connected) return;
    if (!call_tracked_ || snap.call_id != tracked_call_id_) return;
    const std::vector<int16_t> samples = media::pcm16_from_le_bytes(pcm.data(), pcm.size(), channels);
    if (samples.empty()) return;
    audio_bridge_.on_ai_downlink(samples.data(), samples.size(), sample_rate);
}

void AppController::handle_ai_audio_flush() {
    audio_bridge_.flush_ai();
    if (call_tracked_ && !tracked_call_id_.empty()) sip_engine_->flush_remote_audio(tracked_call_id_);
}

void AppController::pump_audio(int64_t now) {
    if (!media_ || !calls_ || !calls_->has_active_call()) {
        audio_bridge_.discard_pending();
        return;
    }
    const CallSnapshot snap = calls_->snapshot();
    const std::string cid = snap.call_id;
    if (!call_tracked_ || tracked_call_id_ != cid) return;
    const bool connected = snap.state == sip::CallState::Connected;
    const bool recording = media_->is_recording(cid);

    auto append_silence = [&](int64_t elapsed_ms) {
        if (!recording) return;
        const int64_t capped = std::min<int64_t>(elapsed_ms, 1000);
        const size_t frames = static_cast<size_t>(capped) * 16;  // 16 kHz 单声道帧数
        if (frames == 0) return;
        std::vector<int16_t> zeros(frames, 0);
        media_->append(cid, zeros.data(), zeros.data(), frames, nullptr);
        last_audio_append_ms_ = now;
    };

    if (!connected) {
        // 保持/转接中：丢弃媒体缓冲并写静音占位（Q10/Q11），不向 AI 发送也不注入播报
        audio_bridge_.discard_pending();
        if (last_audio_append_ms_ > 0 && now - last_audio_append_ms_ >= 250) {
            append_silence(now - last_audio_append_ms_);
        }
        return;
    }

    media::AudioBridge::Output out = audio_bridge_.pump();
    // AI 下行 TTS → 注入远端（仅 AI 接管中；引擎按 20 ms 节奏发送）
    if (!out.playback.empty() && snap.ai_active) {
        sip_engine_->push_remote_audio(cid, out.playback.data(), out.playback.size());
    }
    // 客户音频 → AI 上行（仅 AI 接管且 WebSocket 已连接；20 ms 帧）
    if (snap.ai_active && snap.ws_connected) {
        for (const auto& frame : out.uplink) ai_->push_customer_audio(frame);
    }
    // 录音双声道落盘（左=本地麦 + AI 播报，右=客户远端）
    bool wrote = false;
    if (recording && !out.rec_right.empty()) {
        std::string err;
        if (media_->append(cid, out.rec_left.data(), out.rec_right.data(), out.rec_right.size(), &err)) {
            wrote = true;
            last_audio_append_ms_ = now;
        } else if (!audio_append_error_logged_) {
            audio_append_error_logged_ = true;
            diag_.warn("app", "REC_APPEND_FAILED " + err, now);
        }
    }
    if (!wrote && last_audio_append_ms_ > 0 && now - last_audio_append_ms_ >= 250) {
        // 媒体流暂未到达（tap 未起流/无音频设备）：按墙钟补静音，保持录音时间轴连续
        append_silence(now - last_audio_append_ms_);
    }
}

void AppController::finish_recording_for_call(const CallRecord& record) {
    if (!media_ || !call_tracked_) return;
    if (!media_->is_recording(tracked_call_id_)) return;
    media::FinishedRecording fin;
    std::string err;
    if (media_->stop(tracked_call_id_, clock_.now_ms(), &fin, &err)) {
        const int days = settings_.get_int("recording.retention_days", 180);
        const int64_t retention = retention_deadline(record.started_at, days);
        recordings_.insert(fin, retention, clock_.now_ms(), nullptr);
    } else {
        diag_.warn("app", "REC_STOP_FAILED " + err, clock_.now_ms());
    }
}

void AppController::on_call_ended(const CallRecord& record, bool transferred) {
    const int64_t now = clock_.now_ms();
    diag_.info("app", "CALL_ENDED id=" + record.id + " result=" + record.result +
                           " started_at=" + std::to_string(record.started_at) +
                           " number=" + record.number + " transferred=" +
                           (transferred ? std::string("1") : std::string("0")),
               now);
    finish_recording_for_call(record);

    // 转写落库（AI 会话期间累计的转写分段）
    std::string recording_id;
    {
        CallRecord fresh;
        if (records_.get(record.id, fresh)) recording_id = fresh.recording_id;
    }
    if (!segments_.empty()) {
        Transcript t;
        t.recording_id = recording_id;
        t.call_record_id = record.id;
        t.segments = segments_;
        t.speaker_count = count_speakers(segments_);
        t.source = "ai_ws";
        t.updated_at = now;
        // 本地规则生成摘要（AI 服务不下发摘要时兜底，PRD 7.2.4 / Q2）
        generate_summary(segments_, t.summary);
        std::string terr;
        if (transcripts_.save(t, &terr)) {
            mail_.on_transcript_ready(record.id, now);
            if (listener_) listener_->on_transcript_ready(record.id);
        } else {
            diag_.warn("app", "TRANSCRIPT_SAVE_FAILED " + terr, now);
        }
    } else if (!recording_id.empty() && record.ai_involved) {
        // 有 AI 参与但没有转写文本：标记完成，避免长期 pending
        transcripts_.set_status(record.id, "none");
    }

    // 重新读取（录音编号/转写状态已回填）
    CallRecord final_rec = record;
    records_.get(record.id, final_rec);

    // 邮件入队
    if (settings_.get_bool("mail.enabled", false)) {
        std::string merr;
        if (!mail_.enqueue_for_call(final_rec, now, &merr) && !merr.empty()) {
            diag_.warn("app", "MAIL_ENQUEUE_FAILED " + merr, now);
        }
    }

    // 遥测 call.record
    if (relay_.enabled() && settings_.get_bool("telemetry.report_quality", true)) {
        relay_.emit_call_record(final_rec, ai_agent_id(), now);
    }

    const std::string mail_suffix = mail_.toast_suffix();
    const bool had_recording = !final_rec.recording_id.empty();
    const bool ai_was_connected = record.ai_involved || !last_ai_state_.empty();
    if (transferred) {
        std::string tgt = record.transfer_target;
        if (final_rec.transfer_target.size()) tgt = final_rec.transfer_target;
        toast("已转接至 " + (tgt.empty() ? std::string("对方") : tgt) +
                  "，通话移出本机，AI 连接已自动断开" + mail_suffix);
    } else if (had_recording && (ai_was_connected || !segments_.empty())) {
        toast("通话已结束，AI 连接已自动断开，录音与转写已保存" + mail_suffix);
    } else if (had_recording) {
        toast("通话已结束，录音已保存至「录音与转写」" + mail_suffix);
    } else if (record.result == "missed" || record.result == "rejected" ||
               record.result == "unanswered" || record.result == "failed") {
        toast("通话已结束" + mail_suffix);
    } else {
        toast("通话已结束" + mail_suffix);
    }

    audio_bridge_.reset();
    last_audio_append_ms_ = 0;
    audio_append_error_logged_ = false;
    tracked_ai_active_ = false;
    call_tracked_ = false;
    tracked_call_id_.clear();
    tracked_record_id_.clear();
    tracked_connected_at_ = 0;
    segments_.clear();
    partial_open_ = false;
    ai_latency_ms_ = 0;
    last_ai_state_.clear();
    insight_text_.clear();
    if (listener_) listener_->on_changed();
}

void AppController::on_transfer_progress(sip::TransferOutcome outcome, int sip_code,
                                         const std::string& target) {
    if (outcome == sip::TransferOutcome::Failed) {
        diag_.warn("app", "transfer failed target=" + target + " sip_code=" + std::to_string(sip_code),
                   clock_.now_ms());
        // 人工手动转接失败时给出明确提示（含 SIP 码，便于区分 403 无权限/404 分机不存在/486 忙等）
        std::string msg = "转接失败，通话已恢复";
        if (sip_code > 0) msg += "（SIP " + std::to_string(sip_code) + "）";
        toast(msg, true);
    }
    if (listener_) listener_->on_changed();
}

void AppController::on_consult_state(sip::CallState state, int sip_code) {
    (void)state;
    (void)sip_code;
    if (listener_) listener_->on_changed();
}

void AppController::on_toast(const std::string& message, bool is_error) {
    toast(message, is_error);
}

void AppController::on_missed_call_reminder(const CallSnapshot& snapshot) {
    (void)snapshot;
    toast("未接来电：" + snapshot.number, true);
    if (listener_) listener_->on_changed();
}

void AppController::on_registration_changed(const std::string& account_id,
                                            const sip::RegRuntime& rt) {
    diag_.info("sip", "registration account=" + account_id + " state=" + sip::to_string(rt.state) +
                          " code=" + std::to_string(rt.code),
               clock_.now_ms());
    if (listener_) listener_->on_changed();
}

}  // namespace calldesk
