// SPDX-License-Identifier: GPL-3.0-or-later
// 应用控制器：装配全部服务（SIP / 通话 / AI / 录音 / 转写 / 邮件 / 遥测 / 更新 / 诊断），
// 编排通话生命周期（录音落盘、转写落库、邮件入队、遥测事件上报）与 UI 操作入口。
// 纯 C++17，不依赖 Qt，可用 Mock 依赖在无外部环境下完整运行。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ai/ai_controller.h"
#include "ai/scripted_ai_transport.h"
#include "autostart/autostart_platform.h"
#include "calls/call_manager.h"
#include "contacts/contact_repository.h"
#include "core/time_util.h"
#include "diagnostics/diag_bundle.h"
#include "diagnostics/diag_log.h"
#include "diagnostics/sip_pcap.h"
#include "mail/mail_service.h"
#include "media/audio_bridge.h"
#include "media/recording_manager.h"
#include "records/call_record_repository.h"
#include "records/recording_repository.h"
#include "sip/account_repository.h"
#include "sip/mock_sip_engine.h"
#include "telemetry/relay_service.h"
#include "transcription/transcript_store.h"
#include "updater/update_engine.h"

namespace calldesk {

struct AppPaths {
    std::string data_dir;
    std::string recordings_dir;
    std::string logs_dir;
};

// 外部依赖注入（Qt 构建传入真实传输实现；缺省使用离线/脚本化 Mock）
struct AppDeps {
    std::unique_ptr<Keychain> keychain;
    std::unique_ptr<telemetry::IRelayHttp> relay_http;
    std::unique_ptr<mail::IMailSender> mail_sender;
    ai::AiController::TransportFactory ai_transport_factory;
    // 应用安装根目录（macOS 为 .app bundle 路径；Windows/Linux 为安装目录）。
    // 非空时更新器使用真实文件系统安装器（FilesystemUpdatePlatform），否则回退 Mock（测试/无安装目录）。
    std::string install_root;
    // 可执行文件完整路径（开机自启 LaunchAgent 的 ProgramArguments；非空时装配真实自启平台，
    // 否则回退 Mock，测试/无安装场景不落盘）。
    std::string exec_path;
};

class AppController : public CallManagerListener,
                      public sip::SipEventListener,
                      public sip::SipAudioListener {
public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void on_toast(const std::string& text, bool is_error) = 0;
        virtual void on_changed() = 0;
        virtual void on_incoming(const CallSnapshot& snapshot) { (void)snapshot; }
        // 转写完成（含本地生成摘要）落库后回调，供桌面通知「一键查看摘要」使用
        virtual void on_transcript_ready(const std::string& call_record_id) { (void)call_record_id; }
    };

    AppController(AppPaths paths, AppDeps deps, bool demo_seed);
    ~AppController() override;

    bool initialize(std::string* error = nullptr);
    void tick();
    void shutdown();

    void set_listener(Listener* l) { listener_ = l; }

    // ---- 服务访问 ----
    AppPaths& paths() { return paths_; }
    Database& db() { return db_; }
    SettingsStore& settings() { return settings_; }
    Keychain& keychain() { return *keychain_; }
    CallRecordRepository& records() { return records_; }
    RecordingRepository& recordings() { return recordings_; }
    TranscriptStore& transcripts() { return transcripts_; }
    ContactRepository& contacts() { return contacts_; }
    sip::AccountRepository& accounts() { return accounts_; }
    sip::ISipEngine& sip() { return *sip_engine_; }
    sip::MockSipEngine* mock_sip() { return mock_sip_; }
    bool using_real_sip() const { return real_sip_; }
    CallManager& calls() { return *calls_; }
    ai::AiController& ai() { return *ai_; }
    mail::MailService& mail() { return mail_; }
    media::RecordingManager& media() { return *media_; }
    const media::AudioBridge& audio_bridge() const { return audio_bridge_; }
    telemetry::RelayService& relay() { return relay_; }
    diagnostics::DiagLog& diag() { return diag_; }
    diagnostics::SipPcapWriter& pcap() { return pcap_; }
    updater::UpdateEngine* updater() { return updater_.get(); }
    updater::IUpdatePlatform* update_platform() { return update_platform_; }
    autostart::IAutostartPlatform* autostart() { return autostart_platform_.get(); }

    // ---- UI 操作入口（带 Toast 与日志）----
    void toast(const std::string& text, bool is_error = false);
    bool dial(const std::string& account_id, const std::string& number, std::string* error = nullptr);
    bool toggle_mute();
    bool toggle_hold();
    bool toggle_record();
    bool hangup();
    bool toggle_ai_takeover();
    bool barge_in();
    bool answer_incoming(bool ai_mode);
    bool reject_incoming();
    bool blind_transfer(const std::string& target, std::string* error = nullptr);
    bool start_attended_transfer(const std::string& target, std::string* error = nullptr);
    bool complete_attended_transfer(std::string* error = nullptr);
    bool cancel_attended_transfer(std::string* error = nullptr);
    // 通话中 DTMF 按键（RFC 2833 优先，回退 SIP INFO）：仅接通态可发送
    bool send_dtmf(const std::string& digits);
    // 音频设备（PRD 6.10.1）：枚举当前 SIP 引擎设备；按 settings.audio 应用选择
    std::vector<sip::SipAudioDevice> audio_devices() const { return sip_engine_->audio_devices(); }
    void apply_audio_settings();
    bool start_audio_test(int duration_ms) { return sip_engine_->start_audio_test(duration_ms); }
    sip::SipAudioTestResult audio_test_result() const { return sip_engine_->audio_test_result(); }
    // 实时电平（0..1）：声波条由麦克风/远端/AI 播报电平驱动
    media::AudioLevels audio_levels() const { return audio_bridge_.levels(); }
    // 诊断包（PRD 7.7.3）：解析后的日志目录；导出时由控制器补齐目录/版本/配置快照/实时日志缓冲
    std::string diag_dir() const;
    std::string diag_pcap_dir() const;
    diagnostics::BundleResult export_diag_bundle(diagnostics::BundleRequest req);
    // 线路：保存配置并重新注册 / 删除 / 设为默认 / 测试连接
    bool save_account(sip::Account& acc, const std::string& password, std::string* error = nullptr);
    bool remove_account(const std::string& id, std::string* error = nullptr);
    bool set_default_account(const std::string& id, std::string* error = nullptr);
    bool set_account_enabled(const std::string& id, bool enabled, std::string* error = nullptr);
    // 设置保存后的联动（重启遥测循环、重建转写策略等）
    void on_settings_changed(const std::string& section);
    // 开机自启：设置 general.launch_at_login 后调用，注册/注销系统登录项
    void apply_autostart_setting();

    // 遥测「立即上报」
    bool telemetry_report_now(bool* authorized_out = nullptr);
    // AI 「测试连接」（异步，由 tick 推进）
    void begin_ai_test();
    bool ai_test_running() const { return ai_test_state_ == AiTestState::Running; }
    bool ai_test_done() const { return ai_test_state_ == AiTestState::Succeeded || ai_test_state_ == AiTestState::Failed; }
    bool ai_test_ok() const { return ai_test_state_ == AiTestState::Succeeded; }
    std::string ai_test_message() const { return ai_test_message_; }
    int ai_test_elapsed_ms() const { return ai_test_elapsed_ms_; }
    bool ai_test_bot_ready_missing() const { return ai_test_bot_ready_missing_; }
    void clear_ai_test() { ai_test_state_ = AiTestState::Idle; }

    // 当前通话的实时转写分段（AI 接入期间累计；通话结束后清空）
    const std::vector<TranscriptSegment>& current_segments() const { return segments_; }
    // 通话页「实时洞察」文本（基于实时转写本地生成；无信息时为空串）
    const std::string& current_insight_text() const { return insight_text_; }
    int last_ai_latency_ms() const { return ai_latency_ms_; }
    // 通话结束时是否已产生录音 / 转写（用于结束 Toast 与界面）
    bool recording_active_for_call(const std::string& call_id) const;

    // 演示 / 联调辅助（Mock SIP）：模拟来电
    bool simulate_incoming(const std::string& from);

    // ---- CallManagerListener（AiController 转发）----
    void on_call_changed(const CallSnapshot& snapshot) override;
    void on_incoming_call(const CallSnapshot& snapshot) override;
    void on_call_ended(const CallRecord& record, bool transferred) override;
    void on_transfer_progress(sip::TransferOutcome outcome, int sip_code,
                              const std::string& target) override;
    void on_consult_state(sip::CallState state, int sip_code) override;
    void on_toast(const std::string& message, bool is_error) override;
    void on_missed_call_reminder(const CallSnapshot& snapshot) override;

    // ---- SipAudioListener（真实 SIP 引擎媒体 tap / AI 音频桥）----
    void on_sip_capture_audio(const std::string& call_id, const int16_t* pcm,
                              size_t samples) override;
    void on_sip_remote_audio(const std::string& call_id, const int16_t* pcm,
                             size_t samples) override;

    // ---- SipEventListener（注册状态转发）----
    void on_registration_changed(const std::string& account_id,
                                 const sip::RegRuntime& rt) override;
    void on_incoming_call(const sip::CallInfo&) override {}
    void on_call_state_changed(const sip::CallInfo&) override {}
    void on_transfer_progress(const std::string& call_id, sip::TransferOutcome outcome,
                              int sip_code, const std::string& target) override {
        (void)call_id;
        (void)outcome;
        (void)sip_code;
        (void)target;
    }

private:
    struct TestListener : ai::AiSessionListener {
        std::string failure;
        void on_ai_failed(const std::string& reason) override { failure = reason; }
    };

    void seed_demo_data();
    void seed_default_accounts();
    void seed_default_contacts();
    void start_auto_recording(const CallSnapshot& snapshot);
    void handle_ai_event(const ai::AiUiEvent& ev);
    media::AudioBridgeConfig bridge_config() const;
    void configure_audio_bridge();
    // 媒体音频桥：录音双声道 / AI 上下行 / 保持静音占位（tick 调用）
    void pump_audio(int64_t now_ms);
    void handle_ai_downlink(const std::vector<uint8_t>& pcm, int sample_rate, int channels);
    void handle_ai_audio_flush();
    void finish_recording_for_call(const CallRecord& record);
    void apply_relay_policy();
    void ensure_relay_running();
    std::string recording_dir() const;
    std::string ai_agent_id() const;
    void emit_deployment_state();
    void maybe_run_retention();

    AppPaths paths_;
    SystemClock clock_;
    std::unique_ptr<Keychain> keychain_;
    ai::AiController::TransportFactory ai_transport_factory_stored_;
    std::unique_ptr<telemetry::IRelayHttp> relay_http_;
    std::unique_ptr<mail::IMailSender> mail_sender_;
    Database db_;
    SettingsStore settings_;
    CallRecordRepository records_;
    RecordingRepository recordings_;
    TranscriptStore transcripts_;
    ContactRepository contacts_;
    sip::AccountRepository accounts_;
    std::unique_ptr<sip::ISipEngine> sip_engine_;
    sip::MockSipEngine* mock_sip_ = nullptr;
    bool real_sip_ = false;
    std::unique_ptr<CallManager> calls_;
    std::shared_ptr<ai::DeferredQueue> ai_queue_;
    std::unique_ptr<ai::AiController> ai_;
    std::unique_ptr<media::RecordingManager> media_;
    media::AudioBridge audio_bridge_;
    mail::MailService mail_;
    telemetry::RelayService relay_;
    diagnostics::DiagLog diag_;
    diagnostics::SipPcapWriter pcap_;
    updater::IUpdatePlatform* update_platform_ = nullptr;
    updater::MockUpdateHost* update_host_ = nullptr;
    std::unique_ptr<updater::IUpdatePlatform> update_platform_owner_;
    std::unique_ptr<updater::MockUpdateHost> update_host_owner_;
    std::unique_ptr<updater::UpdateEngine> updater_;
    std::string install_root_;
    std::unique_ptr<autostart::IAutostartPlatform> autostart_platform_;
    std::string exec_path_;

    Listener* listener_ = nullptr;
    bool demo_seed_ = false;
    bool initialized_ = false;
    bool relay_started_ = false;

    // 通话生命周期内的录音 / 转写上下文
    bool call_tracked_ = false;
    std::string tracked_call_id_;
    std::string tracked_record_id_;
    int64_t tracked_connected_at_ = 0;
    int64_t last_audio_append_ms_ = 0;
    bool audio_append_error_logged_ = false;
    bool tracked_ai_active_ = false;
    std::vector<TranscriptSegment> segments_;
    bool partial_open_ = false;
    std::string partial_speaker_;
    std::string last_ai_state_;
    int ai_latency_ms_ = 0;
    std::string ai_tts_status_;
    std::string insight_text_;
    std::string last_retention_day_;
    int64_t last_relay_policy_sync_ms_ = 0;
    int64_t last_deployment_emit_ms_ = 0;

    // AI 测试连接
    enum class AiTestState { Idle, Running, Succeeded, Failed };
    AiTestState ai_test_state_ = AiTestState::Idle;
    std::unique_ptr<ai::IAiTransport> ai_test_transport_;
    std::unique_ptr<ai::AiSession> ai_test_session_;
    std::unique_ptr<TestListener> ai_test_listener_;
    int64_t ai_test_started_ms_ = 0;
    std::string ai_test_message_;
    int ai_test_elapsed_ms_ = 0;
    bool ai_test_bot_ready_missing_ = false;
};

}  // namespace calldesk
