// SPDX-License-Identifier: GPL-3.0-or-later
// AI 控制器：把 AiSession 与 CallManager / 联系人 / 设置 / 钥匙串编排起来（PRD 6.2 / 6.9 / 7.3.8–7.3.11）：
// - 接通且 ai_active 时按需建 ws（用完即断）；挂断/人工接管时关闭；
// - Client Tools 分发：transfer_to_human / transfer_to_contact / transfer_to_extension / hang_up_call；
// - 告别语时序完成后执行 REFER / BYE；转接失败恢复 AI 并回传失败结果，必要时尝试兜底号码；
// - AI 无响应 6 s 本地转人工；ws 断线/建连失败按 7.3.11 回退。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ai/ai_session.h"
#include "calls/call_manager.h"
#include "contacts/contact_repository.h"
#include "core/time_util.h"
#include "storage/keychain.h"
#include "storage/settings.h"

namespace calldesk::ai {

// 供 UI 订阅的 AI 运行事件（转写、播报文本、状态、工具结果、打断、失败、首帧延迟）
enum class AiUiEventType {
    StateChanged,
    Ready,
    Transcript,
    BotText,
    ToolResult,
    BargeIn,
    Failed,
    Latency,
};

struct AiUiEvent {
    AiUiEventType type = AiUiEventType::StateChanged;
    std::string speaker;   // customer | ai | agent
    std::string text;
    bool is_final = false;
    AiSessionState state = AiSessionState::Idle;
    std::string tool_name;
    std::string error;
    int latency_ms = 0;
    Json payload;
};

// manifest 可下发的转接白/黑名单（兼容参考实现；默认 3–6 位、无名单限制）
struct TransferPolicy {
    int min_len = 3;
    int max_len = 6;
    std::vector<std::string> allowed;
    std::vector<std::string> blocked;  // 支持 "a-b" 区间
};

class AiController : public AiSessionListener, public CallManagerListener {
public:
    using TransportFactory = std::function<std::unique_ptr<IAiTransport>()>;

    AiController(CallManager& calls, SettingsStore& settings, Keychain& keychain,
                 ContactRepository& contacts, Clock& clock, TransportFactory transport_factory);
    ~AiController() override;

    // UI 事件监听（转发 CallManager 事件）
    void set_ui_listener(CallManagerListener* ui) { ui_ = ui; }
    // AI 运行事件回调（转写/播报/工具/状态）；在任意线程回调，UI 需自行切回主线程
    using UiEventCallback = std::function<void(const AiUiEvent&)>;
    void set_ui_event_callback(UiEventCallback cb) { ui_event_cb_ = std::move(cb); }
    // 人工接管后是否仍保持 AI 连接做实时转写（PRD 6.2，默认 true）
    void set_keep_ws_for_transcription(bool keep) { keep_ws_for_transcription_ = keep; }
    void set_transfer_policy(const TransferPolicy& p) { policy_ = p; }
    const TransferPolicy& transfer_policy() const { return policy_; }

    // ---- UI 操作 ----
    // 当前通话是否由 AI 接管中
    bool ai_session_running() const { return session_ != nullptr; }
    AiSessionState session_state() const;
    bool session_active() const;
    // 在已接通的通话上启动 AI（人工接听后转为 AI 接管）
    bool start_ai_on_current_call(std::string* error = nullptr);
    // 人工接管：关闭 AI 会话并退出 AI 模式
    bool take_over_by_human();
    // 人工点「转人工」：按当前默认转人工目标 / 兜底号码发起 REFER
    bool request_human_transfer(const std::string& trigger, std::string* error = nullptr);
    // 「打断播报」
    void cancel_response();
    // 上行客户音频（已重采样至 ai 上行采样率，PCM16LE 单声道）；未激活/告别期间丢弃
    bool push_customer_audio(const std::vector<uint8_t>& pcm);

    // 下行 AI 音频（TTS，PCM16LE、服务端采样率）：仅在 AI 接管（calls_.ai_active）且未被打断门控时回调
    using DownlinkAudioCallback = std::function<void(const std::vector<uint8_t>& pcm, int sample_rate, int channels)>;
    void set_downlink_audio_callback(DownlinkAudioCallback cb) { downlink_cb_ = std::move(cb); }
    // 打断 / 人工接管 / 会话关闭时的「停播清队列」回调（清空引擎注入缓冲）
    void set_audio_flush_callback(std::function<void()> cb) { flush_cb_ = std::move(cb); }
    bool downlink_allowed() const { return downlink_allowed_; }

    // 供设置页调用：写入/读取 AI API Key（仅进钥匙串）
    bool set_api_key(const std::string& key);
    bool has_api_key() const;
    bool config_valid(std::string* error = nullptr) const;

    // 驱动（由应用主循环按 tick 调用）
    void tick(int64_t now_ms);
    void shutdown();

    // ---- AiSessionListener ----
    void on_ai_state_changed(AiSessionState state) override;
    void on_ai_ready() override;
    void on_ai_audio(const std::vector<uint8_t>& pcm, int sample_rate, int channels) override;
    void on_ai_transcript(const std::string& speaker, const std::string& text, bool is_final) override;
    void on_ai_bot_text(const std::string& text) override;
    void on_ai_tool_call(const ToolCall& call) override;
    void on_ai_farewell_complete(FarewellAction action, const std::string& target) override;
    void on_ai_timeout_to_human() override;
    void on_ai_failed(const std::string& reason) override;
    void on_ai_barge_in() override;
    void on_ai_response_started() override;
    void on_ai_log(const std::string& message) override;

    // ---- CallManagerListener（转发给 ui_）----
    void on_call_changed(const CallSnapshot& snapshot) override;
    void on_incoming_call(const CallSnapshot& snapshot) override;
    void on_call_ended(const CallRecord& record, bool transferred) override;
    void on_transfer_progress(sip::TransferOutcome outcome, int sip_code,
                              const std::string& target) override;
    void on_consult_state(sip::CallState state, int sip_code) override;
    void on_toast(const std::string& message, bool is_error) override;
    void on_missed_call_reminder(const CallSnapshot& snapshot) override;

    // 测试观测
    int transcript_events() const { return transcript_events_; }
    int audio_frames_down() const { return audio_frames_down_; }
    int audio_samples_down() const { return audio_samples_down_; }
    const std::string& last_error() const { return last_error_; }
    Json last_tool_result() const { return last_tool_result_; }
    int tool_result_count() const { return tool_result_count_; }
    const std::string& pending_target() const { return pending_target_; }
    bool pending_transfer() const { return pending_action_ == PendingAction::Transfer; }

private:
    enum class PendingAction { None, Transfer, HangUp };

    bool ensure_session(const CallSnapshot& snap, std::string* error);
    void close_session(int code);
    void flush_retired();
    void dispatch_tool(const ToolCall& call);
    void finish_tool(const ToolCall& call, const Json& result);
    void start_farewell(const ToolCall& call, FarewellAction action, const std::string& target);
    void handle_transfer_failed(int sip_code, const std::string& target);
    std::string default_handover_target() const;
    std::string fallback_target() const;
    std::string api_key() const;
    void toast(const std::string& msg, bool is_error) {
        if (ui_) ui_->on_toast(msg, is_error);
    }

    CallManager& calls_;
    SettingsStore& settings_;
    Keychain& keychain_;
    ContactRepository& contacts_;
    Clock& clock_;
    TransportFactory transport_factory_;
    CallManagerListener* ui_ = nullptr;
    UiEventCallback ui_event_cb_;
    bool keep_ws_for_transcription_ = true;
    void emit_ui_event(const AiUiEvent& ev) const {
        if (ui_event_cb_) ui_event_cb_(ev);
    }
    TransferPolicy policy_;

    std::unique_ptr<IAiTransport> transport_;
    std::unique_ptr<AiSession> session_;
    std::string session_call_id_;
    std::string failed_call_id_;
    int timeout_to_human_sec_ = 6;

    PendingAction pending_action_ = PendingAction::None;
    ToolCall pending_tool_;
    std::string pending_target_;
    std::string pending_trigger_;
    bool fallback_attempted_ = false;
    bool connect_fallback_tried_ = false;

    DownlinkAudioCallback downlink_cb_;
    std::function<void()> flush_cb_;
    bool downlink_allowed_ = true;
    int transcript_events_ = 0;
    int audio_frames_down_ = 0;
    int audio_samples_down_ = 0;
    int tool_result_count_ = 0;
    Json last_tool_result_;
    std::string last_error_;
    bool shutting_down_ = false;

    // 回调重入保护：会话回调内可能同步触发挂断 → 关闭会话；析构延迟到回调栈退出后
    int cb_depth_ = 0;
    std::vector<std::unique_ptr<AiSession>> retired_sessions_;
    std::vector<std::unique_ptr<IAiTransport>> retired_transports_;
    struct CbScope {
        AiController& c;
        explicit CbScope(AiController& owner) : c(owner) { ++c.cb_depth_; }
        ~CbScope() { --c.cb_depth_; }
    };
};

}  // namespace calldesk::ai
