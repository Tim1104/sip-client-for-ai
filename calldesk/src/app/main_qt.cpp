// SPDX-License-Identifier: GPL-3.0-or-later
// 应用入口：单实例（QLockFile + QLocalServer）、装配 AppController（SQLite / 设置 / SIP Mock / AI / 录音 /
// 转写 / 邮件 / 遥测 / 更新 / 诊断）、加载全局主题并显示主窗口（8 视图 + 3 浮层 + Toast）。
// 需要 Qt 6；未安装 Qt 时 CMake 跳过本目标（core + 测试仍可构建）。
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFont>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QThread>
#include <QTimer>
#include <QTranslator>
#include <QVariant>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ai/ai_controller.h"
#include "app/app_controller.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/rules/config_rules.h"
#include "sip/sip_types.h"
#include "storage/keychain.h"
#include "storage/settings.h"
#include "ui/main_window_qt.h"
#include "ui/net_proxy_qt.h"
#include "ui/qt_ai_transport_qt.h"
#include "ui/qt_smtp_sender_qt.h"
#include "ui/relay_http_qt.h"
#include "ui/ui_kit_qt.h"

namespace {

std::string trim_copy(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(b, e - b);
}

// 解析 .env 风格的 KEY=VALUE 文件（# 注释、export 前缀、成对引号均允许）
bool load_env_file(const std::string& path, std::map<std::string, std::string>& out,
                   std::string& err) {
    std::ifstream in(path);
    if (!in) {
        err = "无法读取配置文件：" + path;
        return false;
    }
    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim_copy(line);
        if (t.empty() || t[0] == '#') continue;
        if (t.rfind("export ", 0) == 0) t = trim_copy(t.substr(7));
        const auto eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim_copy(t.substr(0, eq));
        std::string v = trim_copy(t.substr(eq + 1));
        if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') ||
                              (v.front() == '\'' && v.back() == '\''))) {
            v = v.substr(1, v.size() - 2);
        }
        if (!k.empty()) out[k] = v;
    }
    return true;
}

std::string env_get(const std::map<std::string, std::string>& env, const std::string& key,
                    const std::string& def = "") {
    auto it = env.find(key);
    return it == env.end() || it->second.empty() ? def : it->second;
}

int env_int(const std::map<std::string, std::string>& env, const std::string& key, int lo, int hi) {
    auto it = env.find(key);
    if (it == env.end() || it->second.empty()) return 0;
    char* end = nullptr;
    const long v = std::strtol(it->second.c_str(), &end, 10);
    if (end == it->second.c_str()) return 0;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return static_cast<int>(v);
}

// 把部署用 .env 中的 SIP / AI / 遥测配置写入当前数据目录（凭证进钥匙串，不打印、不落库）
bool apply_env_profile(calldesk::AppController& ctrl, const std::string& path, std::string& err) {
    std::map<std::string, std::string> env;
    if (!load_env_file(path, env, err)) return false;
    if (env.empty()) {
        err = "配置文件中没有可导入的键值";
        return false;
    }
    auto set_setting = [&ctrl, &err](const std::string& key, const calldesk::Json& value) {
        std::string e;
        if (!ctrl.settings().set(key, value, &e)) {
            err = e.empty() ? "保存设置失败：" + key : e;
            return false;
        }
        return true;
    };

    // ---- SIP 线路 ----
    const std::string sip_host_raw = env_get(env, "SIP_SERVER_HOST");
    const std::string sip_user = env_get(env, "SIP_USERNAME");
    if (!sip_host_raw.empty() || !sip_user.empty()) {
        if (sip_host_raw.empty() || sip_user.empty()) {
            err = "SIP 配置不完整：需要同时提供 SIP_SERVER_HOST 与 SIP_USERNAME";
            return false;
        }
        std::string host = sip_host_raw;
        if (host.rfind("sip:", 0) == 0) host = host.substr(4);
        const std::string port = env_get(env, "SIP_SERVER_PORT", "5060");
        const std::string domain = env_get(env, "SIP_DOMAIN", host);
        const std::string password = env_get(env, "SIP_PASSWORD");

        calldesk::sip::Account acc;
        bool found = false;
        for (const auto& a : ctrl.accounts().list_all()) {
            if (a.username == sip_user && a.type == "pbx") {
                acc = a;
                found = true;
                break;
            }
        }
        if (!found) {
            acc.name = env_get(env, "SIP_ACCOUNT_NAME", "SIP 分机 " + sip_user);
            acc.type = "pbx";
            acc.username = sip_user;
            acc.display = sip_user;
            acc.enabled = true;
            acc.is_default_outbound = true;
            acc.reg_expires = 300;
            acc.keepalive = 30;
        }
        acc.domain = domain;
        acc.server = "sip:" + host + ":" + port;
        acc.enabled = true;
        std::string save_err;
        if (!ctrl.save_account(acc, password, &save_err)) {
            err = save_err.empty() ? "保存 SIP 线路失败" : save_err;
            return false;
        }
        if (!acc.is_default_outbound && ctrl.accounts().default_outbound_id().empty()) {
            ctrl.set_default_account(acc.id, &save_err);
        }
        std::printf("SIP 线路已保存：%s @ %s:%s（域 %s）%s\n", sip_user.c_str(), host.c_str(),
                    port.c_str(), domain.c_str(), password.empty() ? "" : " · 密码已写入钥匙串");
    }

    // ---- AI 接入 ----
    const std::string ai_url = env_get(env, "PIPECAT_SERVER_URL");
    if (!ai_url.empty()) {
        const auto v = calldesk::rules::validate_ai_endpoint(ai_url);
        if (!v.ok) {
            err = v.message;
            return false;
        }
        if (!set_setting("ai.endpoint", calldesk::Json(ai_url))) return false;
    }
    std::string agent = env_get(env, "PIPECAT_AGENT_ID");
    if (agent.empty()) agent = env_get(env, "PIPECAT_PERSONA_ID");
    if (!agent.empty()) {
        const auto v = calldesk::rules::validate_agent_id(agent);
        if (!v.ok) {
            err = v.message;
            return false;
        }
        if (!set_setting("ai.agent_id", calldesk::Json(calldesk::rules::normalize_uuid(agent)))) {
            return false;
        }
    }
    const std::string ai_key = env_get(env, "PIPECAT_API_KEY");
    if (!ai_key.empty()) {
        const auto v = calldesk::rules::validate_api_key(ai_key);
        if (!v.ok) {
            err = v.message;
            return false;
        }
        if (!ctrl.ai().set_api_key(ai_key)) {
            err = "API Key 写入钥匙串失败（系统钥匙串不可用）";
            return false;
        }
    }
    if (!ai_url.empty() || !agent.empty() || !ai_key.empty()) {
        std::printf("AI 接入已保存：%s · Agent %s%s\n", ai_url.c_str(),
                    calldesk::rules::normalize_uuid(agent).c_str(),
                    ai_key.empty() ? "" : " · API Key 已写入钥匙串");
    }

    // ---- 遥测 ----
    const std::string relay_url = env_get(env, "RELAY_BASE_URL");
    if (!relay_url.empty()) {
        const auto v = calldesk::rules::validate_telemetry_url(relay_url);
        if (!v.ok) {
            err = v.message;
            return false;
        }
        if (!set_setting("telemetry.relay_base_url", calldesk::Json(relay_url))) return false;
        if (!set_setting("telemetry.enabled", calldesk::Json(true))) return false;
    }
    const std::string node_token = env_get(env, "RELAY_NODE_TOKEN");
    if (!node_token.empty()) {
        const std::string ref =
            ctrl.settings().get_string("telemetry.node_token_ref", "keychain://relay.node_token");
        if (!ctrl.keychain().set(calldesk::keychain_key_from_ref(ref), node_token)) {
            err = "节点令牌写入钥匙串失败（系统钥匙串不可用）";
            return false;
        }
    }
    const int hb_sec = env_int(env, "RELAY_HEARTBEAT_INTERVAL_SECONDS", 5, 3600);
    if (hb_sec > 0 && !set_setting("telemetry.heartbeat_interval_sec", calldesk::Json(hb_sec))) {
        return false;
    }
    const int report_sec = env_int(env, "RELAY_REPORT_INTERVAL_SECONDS", 5, 3600);
    if (report_sec > 0 &&
        !set_setting("telemetry.report_interval_sec", calldesk::Json(report_sec))) {
        return false;
    }
    if (!relay_url.empty() || !node_token.empty()) {
        std::printf("遥测已写入：%s · 心跳 %d 秒 / 事件上报 %d 秒%s\n", relay_url.c_str(),
                    ctrl.settings().get_int("telemetry.heartbeat_interval_sec", 30),
                    ctrl.settings().get_int("telemetry.report_interval_sec", 60),
                    node_token.empty() ? "" : " · 节点令牌已写入钥匙串");
    }

    ctrl.on_settings_changed("ai");
    ctrl.on_settings_changed("telemetry");
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    calldesk::apply_environment_proxy();
    QApplication::setApplicationName(QStringLiteral("CallDesk AI"));
    QApplication::setOrganizationName(QStringLiteral("CallDesk"));
    QApplication::setApplicationDisplayName(QStringLiteral("CallDesk AI"));
    QApplication::setFont(QFont(QStringLiteral("PingFang SC"), 13));
    // 托盘模式下关闭窗口不退出程序（由托盘图标「退出」显式结束）
    QApplication::setQuitOnLastWindowClosed(false);

    // 部署辅助：--apply-env <文件> 导入 SIP / AI / 遥测配置后退出
    QString apply_env_path;
    {
        const QStringList all_args = QCoreApplication::arguments();
        for (int i = 1; i + 1 < all_args.size(); ++i) {
            if (all_args.at(i) == QLatin1String("--apply-env")) {
                apply_env_path = all_args.at(i + 1);
                break;
            }
        }
    }

    // 数据目录：默认走平台约定；可用 CALLDESK_DATA_DIR 指定独立配置目录（便于演示 / 测试）
    std::string data_dir = calldesk::paths::data_dir();
    std::string rec_dir = calldesk::paths::recordings_dir();
    std::string log_dir = calldesk::paths::logs_dir();
    const QString override_dir = qEnvironmentVariable("CALLDESK_DATA_DIR").trimmed();
    if (!override_dir.isEmpty()) {
        data_dir = override_dir.toStdString();
        rec_dir = (QDir(override_dir).filePath(QStringLiteral("recordings"))).toStdString();
        log_dir = (QDir(override_dir).filePath(QStringLiteral("logs"))).toStdString();
        qputenv("CALLDESK_RECORDINGS_DIR", QByteArray::fromStdString(rec_dir));
    }
    QDir().mkpath(QString::fromStdString(data_dir));
    QDir().mkpath(QString::fromStdString(rec_dir));
    QDir().mkpath(QString::fromStdString(log_dir));

    // 单实例（PRD 9.2）：第二个实例通知已运行实例前置窗口后退出
    const QString lock_path = QDir(QString::fromStdString(data_dir)).filePath(QStringLiteral("calldesk.lock"));
    QLockFile lock(lock_path);
    if (!lock.tryLock(100)) {
        QLocalSocket socket;
        socket.connectToServer(QStringLiteral("calldesk-single-instance"));
        if (socket.waitForConnected(300)) {
            socket.write("activate");
            socket.flush();
            socket.waitForBytesWritten(300);
        }
        return 0;
    }

    calldesk::AppPaths paths;
    paths.data_dir = data_dir;
    paths.recordings_dir = rec_dir;
    paths.logs_dir = log_dir;

    calldesk::AppDeps deps;  // 遥测 / AI / 邮件使用真实传输（可用 CALLDESK_OFFLINE=1 回退离线桩/Mock）
    // 应用安装根目录：macOS 为 .app bundle 所在目录；Windows/Linux 为可执行文件目录。
    // 传给更新器作为真实安装器（FilesystemUpdatePlatform）的目标；为空则回退 Mock。
#if defined(__APPLE__)
    // applicationDirPath() 返回 <bundle>/Contents/MacOS；向上两级得 .app bundle 路径
    deps.install_root =
        QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../..")).toStdString();
#else
    deps.install_root = QCoreApplication::applicationDirPath().toStdString();
#endif
    // 开机自启 LaunchAgent 的 ProgramArguments：当前可执行文件完整路径（跨平台取 applicationFilePath）。
    deps.exec_path = QCoreApplication::applicationFilePath().toStdString();
    if (qEnvironmentVariable("CALLDESK_OFFLINE") != QLatin1String("1")) {
        deps.relay_http = std::make_unique<calldesk::QtRelayHttp>();
        deps.ai_transport_factory = []() -> std::unique_ptr<calldesk::ai::IAiTransport> {
            return std::make_unique<calldesk::QtAiTransport>();
        };
        deps.mail_sender = std::make_unique<calldesk::QtSmtpSender>();
    }
    // 演示种子数据：默认不写（真实环境不应出现假线路/假联系人）；仅显式 CALLDESK_DEMO=1 时写入。
    const bool demo_seed =
        qEnvironmentVariable("CALLDESK_DEMO") == QLatin1String("1") && apply_env_path.isEmpty();
    calldesk::AppController ctrl(paths, std::move(deps), demo_seed);
    std::string init_err;
    if (!ctrl.initialize(&init_err)) {
        if (!apply_env_path.isEmpty()) {
            std::fprintf(stderr, "应用初始化失败：%s\n", init_err.c_str());
            return 1;
        }
        QMessageBox::critical(nullptr, QStringLiteral("CallDesk AI"),
                              QStringLiteral("应用初始化失败：%1").arg(QString::fromStdString(init_err)));
        return 1;
    }
    if (!apply_env_path.isEmpty()) {
        std::string import_err;
        const bool ok = apply_env_profile(ctrl, apply_env_path.toStdString(), import_err);
        if (!ok) std::fprintf(stderr, "配置导入失败：%s\n", import_err.c_str());
        ctrl.shutdown();
        return ok ? 0 : 1;
    }

    // 联调自检：CALLDESK_SMTP_SELFTEST=host:port:mode（ssl|starttls|plain）用真实 SMTP 传输发测试邮件；
    // 可选 CALLDESK_SMTP_TO / CALLDESK_SMTP_FROM / CALLDESK_SMTP_PASS（本地模拟服务器联调）。
    const QString smtp_selftest = qEnvironmentVariable("CALLDESK_SMTP_SELFTEST").trimmed();
    if (!smtp_selftest.isEmpty()) {
        const QStringList parts = smtp_selftest.split(QLatin1Char(':'));
        const QString host = parts.value(0);
        const int port = parts.value(1).toInt();
        const QString mode = parts.value(2).isEmpty() ? QStringLiteral("plain") : parts.value(2);
        if (host.isEmpty() || port <= 0) {
            std::fprintf(stderr, "SMTP_SELFTEST 参数应为 host:port:mode\n");
            ctrl.shutdown();
            return 2;
        }
        auto& s = ctrl.settings();
        s.set("mail.enabled", calldesk::Json(true));
        s.set("mail.smtp_host", calldesk::Json(host.toStdString()));
        s.set("mail.smtp_port", calldesk::Json(port));
        s.set("mail.smtp_tls", calldesk::Json(mode.toStdString()));
        const QString to = qEnvironmentVariable("CALLDESK_SMTP_TO", QStringLiteral("test@example.com"));
        const QString from = qEnvironmentVariable("CALLDESK_SMTP_FROM", QStringLiteral("calldesk@example.com"));
        s.set("mail.to", calldesk::Json(to.toStdString()));
        s.set("mail.from", calldesk::Json(from.toStdString()));
        const QString pw = qEnvironmentVariable("CALLDESK_SMTP_PASS", QStringLiteral("secret"));
        ctrl.keychain().set(
            calldesk::keychain_key_from_ref(s.get_string("mail.pass_ref", "keychain://mail.smtp.pass")),
            pw.toStdString());
        const auto r = ctrl.mail().send_test_mail(QStringLiteral("自检节点").toStdString(),
                                                  QStringLiteral("已注册").toStdString(),
                                                  QDateTime::currentMSecsSinceEpoch());
        std::printf("SMTP_SELFTEST ok=%d code=%s text=%s\n", r.ok ? 1 : 0,
                    r.error_code.c_str(), r.error_text.c_str());
        ctrl.shutdown();
        return r.ok ? 0 : 1;
    }

    // 联调自检：CALLDESK_AUDIO_SELFTEST=1 枚举真实声卡设备并跑 3 s 回环自检（播放测试音 + 采集电平）。
    const QString audio_selftest = qEnvironmentVariable("CALLDESK_AUDIO_SELFTEST").trimmed();
    if (!audio_selftest.isEmpty()) {
        int rc = 0;
        const auto devs = ctrl.audio_devices();
        std::printf("AUDIO_SELFTEST real_sip=%d devices=%zu\n", ctrl.using_real_sip() ? 1 : 0,
                    devs.size());
        for (const auto& d : devs) {
            std::printf("AUDIO_SELFTEST device id=%s name=%s in=%d out=%d default=%d\n",
                        d.id.c_str(), d.name.c_str(), d.has_input ? 1 : 0, d.has_output ? 1 : 0,
                        d.is_default ? 1 : 0);
        }
        if (devs.empty()) {
            std::printf("AUDIO_SELFTEST no_device\n");
            rc = 2;
        } else if (!ctrl.start_audio_test(3000)) {
            std::printf("AUDIO_SELFTEST start_failed\n");
            rc = 3;
        } else {
            QElapsedTimer at;
            at.start();
            while (at.elapsed() < 5000) {
                ctrl.tick();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(20);
                const auto res = ctrl.audio_test_result();
                if (res.state == calldesk::sip::AudioTestState::Done ||
                    res.state == calldesk::sip::AudioTestState::Failed) {
                    break;
                }
            }
            const auto res = ctrl.audio_test_result();
            std::printf("AUDIO_SELFTEST state=%d level_permille=%d played=%d err=%s\n",
                        static_cast<int>(res.state), res.input_level_permille,
                        res.output_played ? 1 : 0, res.error.c_str());
            rc = (res.state == calldesk::sip::AudioTestState::Done) ? 0 : 1;
        }
        ctrl.shutdown();
        return rc;
    }

    // 联调自检：CALLDESK_SIP_SELFTEST=reg 验证真实 PJSIP 注册与连接测试；
    // CALLDESK_SIP_SELFTEST=<号码> 发起真实呼出并观察状态迁移（需线路注册成功）。
    const QString sip_selftest = qEnvironmentVariable("CALLDESK_SIP_SELFTEST").trimmed();
    if (!sip_selftest.isEmpty()) {
        auto pump = [&ctrl](int ms) {
            QElapsedTimer t;
            QElapsedTimer media_t;
            t.start();
            media_t.start();
            qint64 fed_ms = 0;
            while (t.elapsed() < ms) {
                // Mock SIP 下按真实时间模拟媒体 tap（本地麦 440 Hz / 远端 660 Hz），
                // 用于验证 录音双声道 + AI 上下行音频桥 的端到端接线。
                if (auto* m = ctrl.mock_sip(); m && ctrl.calls().has_active_call()) {
                    const auto snap = ctrl.calls().snapshot();
                    if (snap.state == calldesk::sip::CallState::Connected) {
                        const qint64 want = media_t.elapsed();
                        if (want - fed_ms >= 20) {
                            size_t n = static_cast<size_t>((want - fed_ms) * 16);  // 16 kHz
                            if (n > 3200) n = 3200;
                            std::vector<int16_t> mic(n), rem(n);
                            for (size_t i = 0; i < n; ++i) {
                                const double idx = static_cast<double>(fed_ms * 16 + static_cast<qint64>(i));
                                mic[i] = static_cast<int16_t>(
                                    1200.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * idx / 16000.0));
                                rem[i] = static_cast<int16_t>(
                                    600.0 * std::sin(2.0 * 3.14159265358979 * 660.0 * idx / 16000.0));
                            }
                            m->simulate_capture_audio(snap.call_id, mic.data(), mic.size());
                            m->simulate_remote_audio(snap.call_id, rem.data(), rem.size());
                            fed_ms = want;
                        }
                    }
                }
                ctrl.tick();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(15);
            }
        };
        int rc = 0;
        std::string acc_id;
        for (const auto& a : ctrl.accounts().list_all()) {
            if (a.enabled) {
                acc_id = a.id;
                break;
            }
        }
        if (acc_id.empty()) {
            std::printf("SIP_SELFTEST no_account\n");
            rc = 2;
        } else {
            bool registered = false;
            QElapsedTimer reg_t;
            reg_t.start();
            while (reg_t.elapsed() < 16000) {
                pump(100);
                if (ctrl.sip().is_registered(acc_id)) {
                    registered = true;
                    break;
                }
                if (ctrl.sip().registration(acc_id).state == calldesk::sip::RegState::Failed) break;
            }
            const auto rt = ctrl.sip().registration(acc_id);
            std::printf("SIP_SELFTEST real_sip=%d account=%s registered=%d state=%s code=%d "
                        "reason=%s err=%s elapsed_ms=%lld\n",
                        ctrl.using_real_sip() ? 1 : 0, acc_id.c_str(), registered ? 1 : 0,
                        calldesk::sip::to_string(rt.state).c_str(), rt.code, rt.reason.c_str(),
                        rt.last_error.c_str(), static_cast<long long>(reg_t.elapsed()));
            if (!registered) {
                rc = 1;
            } else if (sip_selftest == QLatin1String("reg")) {
                const auto tr = ctrl.sip().test_connection(acc_id);
                std::printf("SIP_SELFTEST test_connection ok=%d code=%d rtt_ms=%d msg=%s\n",
                            tr.ok ? 1 : 0, tr.sip_code, tr.rtt_ms, tr.message.c_str());
                rc = tr.ok ? 0 : 1;
            } else {
                const std::string target = sip_selftest.toStdString();
                std::string derr;
                const bool dialed = ctrl.dial(acc_id, target, &derr);
                std::printf("SIP_SELFTEST dial ok=%d target=%s err=%s\n", dialed ? 1 : 0,
                            target.c_str(), derr.c_str());
                if (!dialed) {
                    rc = 3;
                } else {
                    std::string last_state;
                    bool connected = false;
                    QElapsedTimer ct;
                    ct.start();
                    while (ct.elapsed() < 22000) {
                        pump(100);
                        const auto snap = ctrl.calls().snapshot();
                        if (snap.active) {
                            const std::string st = calldesk::sip::to_string(snap.state);
                            if (st != last_state) {
                                last_state = st;
                                std::printf("SIP_SELFTEST call state=%s peer=%s\n", st.c_str(),
                                            snap.number.c_str());
                            }
                            if (snap.state == calldesk::sip::CallState::Connected) {
                                connected = true;
                                pump(2500);
                                break;
                            }
                            if (snap.state == calldesk::sip::CallState::Ended) break;
                        } else if (!last_state.empty()) {
                            break;
                        }
                    }
                    const auto snap = ctrl.calls().snapshot();
                    std::printf("SIP_SELFTEST final connected=%d active=%d state=%s\n",
                                connected ? 1 : 0, snap.active ? 1 : 0,
                                calldesk::sip::to_string(snap.state).c_str());
                    ctrl.hangup();
                    pump(1500);
                    rc = connected ? 0 : 4;
                }
            }
        }
        ctrl.shutdown();
        return rc;
    }

    // 联调自检（开发/验收）：CALLDESK_AI_SELFTEST=test 走「测试连接」；
    // CALLDESK_AI_SELFTEST=<呼叫方分机> 模拟来电并 AI 接听，验证真实 WebSocket 握手与首句。
    const QString ai_selftest = qEnvironmentVariable("CALLDESK_AI_SELFTEST").trimmed();
    if (!ai_selftest.isEmpty()) {
        auto pump = [&ctrl](int ms) {
            QElapsedTimer t;
            QElapsedTimer media_t;
            t.start();
            media_t.start();
            qint64 fed_ms = 0;
            while (t.elapsed() < ms) {
                // Mock SIP 下按真实时间模拟媒体 tap（本地麦 440 Hz / 远端 660 Hz），
                // 用于验证 录音双声道 + AI 上下行音频桥 的端到端接线。
                if (auto* m = ctrl.mock_sip(); m && ctrl.calls().has_active_call()) {
                    const auto snap = ctrl.calls().snapshot();
                    if (snap.state == calldesk::sip::CallState::Connected) {
                        const qint64 want = media_t.elapsed();
                        if (want - fed_ms >= 20) {
                            size_t n = static_cast<size_t>((want - fed_ms) * 16);  // 16 kHz
                            if (n > 3200) n = 3200;
                            std::vector<int16_t> mic(n), rem(n);
                            for (size_t i = 0; i < n; ++i) {
                                const double idx = static_cast<double>(fed_ms * 16 + static_cast<qint64>(i));
                                mic[i] = static_cast<int16_t>(
                                    1200.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * idx / 16000.0));
                                rem[i] = static_cast<int16_t>(
                                    600.0 * std::sin(2.0 * 3.14159265358979 * 660.0 * idx / 16000.0));
                            }
                            m->simulate_capture_audio(snap.call_id, mic.data(), mic.size());
                            m->simulate_remote_audio(snap.call_id, rem.data(), rem.size());
                            fed_ms = want;
                        }
                    }
                }
                ctrl.tick();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(15);
            }
        };
        int rc = 0;
        if (ai_selftest == QLatin1String("test")) {
            ctrl.begin_ai_test();
            QElapsedTimer t;
            t.start();
            while (ctrl.ai_test_running() && t.elapsed() < 36000) pump(100);
            std::printf("AI_SELFTEST ok=%d running=%d message=%s\n", ctrl.ai_test_ok() ? 1 : 0,
                        ctrl.ai_test_running() ? 1 : 0, ctrl.ai_test_message().c_str());
            rc = ctrl.ai_test_ok() ? 0 : 1;
        } else {
            pump(1500);  // 等待 Mock SIP 线路完成注册
            const bool incoming = ctrl.simulate_incoming(ai_selftest.toStdString());
            std::printf("AI_SELFTEST incoming=%d caller=%s\n", incoming ? 1 : 0,
                        ai_selftest.toUtf8().constData());
            if (!incoming) {
                rc = 2;
            } else {
                ctrl.tick();
                // 若账号已开启「AI 自动接待」，tick 内来电已被自动接听，无需重复接听
                bool answered = ctrl.calls().snapshot().state == calldesk::sip::CallState::Connected;
                if (!answered) answered = ctrl.answer_incoming(true);
                std::printf("AI_SELFTEST answered=%d\n", answered ? 1 : 0);
                pump(12000);
                const auto snap = ctrl.calls().snapshot();
                const size_t injected = ctrl.mock_sip() ? ctrl.mock_sip()->injected_audio().size() : 0;
                const bool suppressed = ctrl.mock_sip() ? ctrl.mock_sip()->uplink_suppressed() : false;
                const uint64_t rec_bytes = ctrl.media().dir_size_bytes();
                std::printf("AI_SELFTEST state=%d active=%d ai_active=%d ws=%d ws_conn=%d "
                            "transcripts=%d audio_frames=%d uplink_frames=%d injected=%zu "
                            "suppressed=%d rec_bytes=%llu err=%s\n",
                            static_cast<int>(snap.state), snap.active ? 1 : 0,
                            snap.ai_active ? 1 : 0, snap.ws_requested ? 1 : 0,
                            snap.ws_connected ? 1 : 0, ctrl.ai().transcript_events(),
                            ctrl.ai().audio_frames_down(), ctrl.audio_bridge().uplink_frames_out(),
                            injected, suppressed ? 1 : 0,
                            static_cast<unsigned long long>(rec_bytes),
                            ctrl.ai().last_error().c_str());
                ctrl.hangup();
                pump(800);
            }
        }
        ctrl.shutdown();
        return rc;
    }

    // 加载界面语言（general.language：zh-CN / en）。翻译资源随安装包部署到 <exe>/translations。
    // 未找到对应 .qm 时保持源码文案（中文）不变，不报错。
    {
        const std::string lang = ctrl.settings().get_string("general.language", "zh-CN");
        QStringList names;
        if (lang == "en" || lang == "en-US") {
            names << QStringLiteral("calldesk_en");
        }
        for (const QString& n : names) {
            QStringList search;
            search << QCoreApplication::applicationDirPath() + QStringLiteral("/translations/") + n
                   << QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/translations/") + n
                   << QStringLiteral(":/translations/") + n;
            for (const QString& base : search) {
                auto* t = new QTranslator(&app);
                if (t->load(base)) {
                    app.installTranslator(t);
                    break;
                }
                delete t;
            }
        }
    }

    app.setStyleSheet(calldesk::ui::app_stylesheet());

    calldesk::ui::MainWindow window(&ctrl);

    QLocalServer server;
    QLocalServer::removeServer(QStringLiteral("calldesk-single-instance"));
    server.listen(QStringLiteral("calldesk-single-instance"));
    QObject::connect(&server, &QLocalServer::newConnection, &window, [&server, &window]() {
        while (QLocalSocket* conn = server.nextPendingConnection()) {
            conn->waitForReadyRead(200);
            window.showNormal();
            window.raise();
            window.activateWindow();
            conn->deleteLater();
        }
    });

    window.show();

    // 开发/验收辅助：CALLDESK_SHOT_DIR 指定目录时自动遍历 8 视图与浮层并截图后退出。
    const QString shot_dir = qEnvironmentVariable("CALLDESK_SHOT_DIR").trimmed();
    if (!shot_dir.isEmpty()) {
        QDir().mkpath(shot_dir);
        window.resize(1380, 848);
        struct Step {
            int delay_ms;
            std::function<void()> fn;
        };
        auto steps = std::make_shared<std::vector<Step>>();
        auto shot = [&window, shot_dir](const QString& name) {
            window.grab().save(QDir(shot_dir).filePath(name + QStringLiteral(".png")));
        };
        auto send_escape = [&window]() {
            QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(&window, &press);
            QKeyEvent release(QEvent::KeyRelease, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(&window, &release);
        };

        steps->push_back({700, [&window, shot]() { window.switch_view("dialer"); shot("01_dialer"); }});
        steps->push_back({600, [&window, shot]() { window.dial_number("13800138000"); }});
        steps->push_back({900, [shot]() { shot("02_call"); }});
        steps->push_back({300, [&window]() { window.show_transfer_layer(); }});
        steps->push_back({500, [shot, send_escape]() { shot("03_transfer"); send_escape(); }});
        steps->push_back({500, [&ctrl, &window, shot]() {
            ctrl.hangup();
            window.switch_view("history");
            shot("04_history");
        }});
        steps->push_back({500, [&ctrl, &window, shot]() {
            const auto recs = ctrl.records().recent(1);
            if (!recs.empty()) window.open_record_drawer(QString::fromStdString(recs.front().id));
            shot("05_record_drawer");
        }});
        steps->push_back({400, [send_escape, &window, shot]() {
            send_escape();
            window.switch_view("recordings");
            shot("06_recordings");
        }});
        auto scroll_visible = [&window](int value) {
            for (QScrollArea* sa : window.findChildren<QScrollArea*>()) {
                if (!sa->isVisible()) continue;
                QScrollBar* sb = sa->verticalScrollBar();
                if (!sb || sb->maximum() <= 0) continue;
                sb->setValue(value < 0 ? sb->maximum() : qMin(value, sb->maximum()));
            }
        };

        steps->push_back({500, [&window, shot]() { window.switch_view("contacts"); shot("07_contacts"); }});
        steps->push_back({500, [&window, shot]() { window.switch_view("accounts"); shot("08_accounts"); }});
        steps->push_back({500, [&window, shot]() { window.switch_view("ai"); shot("09_ai"); }});
        steps->push_back({400, [scroll_visible, shot]() {
            scroll_visible(-1);
            shot("09_ai_bottom");
        }});
        steps->push_back({500, [&window, shot, scroll_visible]() {
            window.switch_view("settings");
            scroll_visible(0);
            shot("10_settings");
        }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(520); shot("10_settings_b"); }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(1040); shot("10_settings_c"); }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(1560); shot("10_settings_d"); }});
        steps->push_back({400, [scroll_visible, shot]() { scroll_visible(-1); shot("10_settings_e"); }});
        steps->push_back({600, [&ctrl, &window, shot]() {
            window.switch_view("dialer");
            ctrl.simulate_incoming("13800138000");
        }});
        steps->push_back({900, [&ctrl, shot]() {
            shot("11_incoming");
            ctrl.reject_incoming();
        }});
        steps->push_back({400, [&app]() { app.quit(); }});

        auto index = std::make_shared<size_t>(0);
        auto runner = std::make_shared<std::function<void()>>();
        *runner = [steps, index, runner, &app]() {
            if (*index >= steps->size()) {
                app.quit();
                return;
            }
            const Step step = (*steps)[(*index)++];
            QTimer::singleShot(step.delay_ms, &app, [step, runner]() {
                if (step.fn) step.fn();
                (*runner)();
            });
        };
        QTimer::singleShot(300, &app, [runner]() { (*runner)(); });
    }

    const int rc = app.exec();
    ctrl.shutdown();
    return rc;
}
