// SPDX-License-Identifier: GPL-3.0-or-later
// AI 会话状态机（PRD 7.3.4 建连与首句时序 / 7.3.5 RTVI / 7.3.7–7.3.9 工具与告别语 / 7.3.10 打断 /
// Q36 重连 ≤3 次 1s/2s/4s / 6.9.1 AI 无响应 6 s 转人工）。传输层抽象为 IAiTransport，测试用 MockAiTransport。
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ai/ai_protocol.h"
#include "core/time_util.h"

namespace calldesk::ai {

enum class AiSessionState { Idle, Connecting, Handshaking, Active, Reconnecting, Closed };

inline const char* to_string(AiSessionState s) {
    switch (s) {
        case AiSessionState::Idle: return "idle";
        case AiSessionState::Connecting: return "connecting";
        case AiSessionState::Handshaking: return "handshaking";
        case AiSessionState::Active: return "active";
        case AiSessionState::Reconnecting: return "reconnecting";
        case AiSessionState::Closed: return "closed";
    }
    return "idle";
}

enum class FarewellAction { Transfer, HangUp };

struct AiSessionConfig {
    std::string endpoint;
    std::string agent_id;
    std::string api_key;  // 仅内存，不落日志
    int sample_rate_to_server = 16000;
    int sample_rate_from_server = 8000;
    std::string call_id;        // 内部通话 UUID（X-SIP-Call-UUID）
    std::string caller_number;  // 完整来电号码
    std::string room_number;    // 空 = 由 caller_number 推导（仅 3–6 位内线）
    int timeout_to_human_sec = 6;  // 0 = 关闭本地超时转人工
    int ws_reconnect_max = 3;
    int connect_timeout_ms = 30000;
    int bot_ready_timeout_ms = 10000;
    int welcome_delay_ms = 500;
    int farewell_no_audio_ms = 2000;
    int farewell_silence_ms = 600;
    std::string first_sentence_text = "Hello!";
};

class IAiTransport {
public:
    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void on_transport_open() = 0;
        virtual void on_transport_binary(const std::vector<uint8_t>& data) = 0;
        virtual void on_transport_closed(int code, const std::string& reason) = 0;
    };
    virtual ~IAiTransport() = default;
    virtual void set_listener(Listener* listener) = 0;
    virtual void connect(const std::string& url,
                         const std::map<std::string, std::string>& headers) = 0;
    virtual void send_binary(const std::vector<uint8_t>& data) = 0;
    virtual void close(int code) = 0;
};

class AiSessionListener {
public:
    virtual ~AiSessionListener() = default;
    virtual void on_ai_state_changed(AiSessionState state) { (void)state; }
    virtual void on_ai_ready() {}
    virtual void on_ai_audio(const std::vector<uint8_t>& pcm, int sample_rate, int channels) {
        (void)pcm;
        (void)sample_rate;
        (void)channels;
    }
    // speaker: "customer" | "ai"
    virtual void on_ai_transcript(const std::string& speaker, const std::string& text,
                                  bool is_final) {
        (void)speaker;
        (void)text;
        (void)is_final;
    }
    virtual void on_ai_bot_text(const std::string& text) { (void)text; }
    virtual void on_ai_tool_call(const ToolCall& call) { (void)call; }
    virtual void on_ai_farewell_complete(FarewellAction action, const std::string& target) {
        (void)action;
        (void)target;
    }
    virtual void on_ai_timeout_to_human() {}
    // 建连失败 / 重连耗尽 / 致命错误：reason 为错误码（connect_failed / backend_disconnected / fatal_error）
    virtual void on_ai_failed(const std::string& reason) { (void)reason; }
    virtual void on_ai_barge_in() {}
    // 新一轮 AI 响应开始（bot-llm-started / bot-started-speaking）：允许重新下发 AI 音频
    virtual void on_ai_response_started() {}
    virtual void on_ai_log(const std::string& message) { (void)message; }
};

class AiSession : public IAiTransport::Listener {
public:
    AiSession(IAiTransport& transport, Clock& clock, AiSessionConfig config);
    ~AiSession() override;

    void set_listener(AiSessionListener* listener) { listener_ = listener; }

    bool open(std::string* error = nullptr);
    void tick(int64_t now_ms);
    void close(int code = 1000);

    // 上行客户音频（仅 Active 且非告别期间发送）
    bool send_uplink_audio(const std::vector<uint8_t>& pcm);
    // 「打断播报」：发送打断帧、清本地状态并通知监听者清空下行缓冲
    void cancel_response();
    // 回传 Client Tool 结果（llm-function-call-result）
    void complete_tool_call(const ToolCall& call, const Json& result);
    // 工具 accepted 后进入告别语时序（2.0s 无音频兜底；bot-stopped-speaking 后 600ms 静默）
    void begin_farewell(FarewellAction action, const std::string& target);
    // 转接失败恢复：取消告别态，恢复上行音频
    void resume_after_failed_transfer();

    AiSessionState state() const { return state_; }
    bool active() const { return state_ == AiSessionState::Active; }
    bool bot_speaking() const { return bot_speaking_; }
    bool uplink_allowed() const;
    bool farewell_pending() const { return farewell_; }
    bool farewell_fired() const { return farewell_fired_; }
    int backend_connect_ms() const { return backend_connect_ms_; }
    int first_audio_ms() const { return first_audio_ms_; }
    int reconnect_attempts() const { return reconnect_attempts_; }
    int last_close_code() const { return last_close_code_; }
    const std::string& last_close_reason() const { return last_close_reason_; }
    const std::string& url() const { return url_; }
    const std::map<std::string, std::string>& headers() const { return headers_; }

    // IAiTransport::Listener
    void on_transport_open() override;
    void on_transport_binary(const std::vector<uint8_t>& data) override;
    void on_transport_closed(int code, const std::string& reason) override;

private:
    void set_state(AiSessionState s);
    void fail_session(const std::string& reason);
    void handle_connect_failure();
    void start_reconnect_attempt();
    void handle_unexpected_close();
    void handle_rtvi(const RtviMessage& msg);
    void send_rtvi(const Json& rtvi);
    void send_tools_and_schedule_welcome();
    void arm_no_response();
    void clear_no_response();
    void fire_farewell();
    void log(const std::string& message);
    int64_t now_ms() const { return clock_.now_ms(); }
    static int64_t backoff_ms(int attempts_done) {
        return 1000LL * (1LL << (attempts_done < 0 ? 0 : attempts_done));
    }

    IAiTransport& transport_;
    Clock& clock_;
    AiSessionConfig cfg_;
    AiSessionListener* listener_ = nullptr;

    AiSessionState state_ = AiSessionState::Idle;
    std::string url_;
    std::map<std::string, std::string> headers_;
    bool in_flight_ = false;
    int64_t connect_start_ms_ = 0;
    int backend_connect_ms_ = -1;
    int first_audio_ms_ = -1;
    int64_t ready_at_ms_ = 0;

    bool bot_ready_ = false;
    bool tools_sent_ = false;
    bool welcome_sent_ = false;
    int64_t bot_ready_deadline_ms_ = 0;
    int64_t welcome_at_ms_ = 0;

    int reconnect_attempts_ = 0;
    int64_t reconnect_at_ms_ = 0;
    int last_close_code_ = 0;
    std::string last_close_reason_;

    bool bot_speaking_ = false;
    bool bot_generating_ = false;
    bool bot_tts_ = false;
    // bot-transcription 与 bot-output 对同一句 AI 回复会重复下发，记录上一句去重
    std::string last_bot_transcript_;

    bool no_response_armed_ = false;
    int64_t no_response_deadline_ms_ = 0;

    bool farewell_ = false;
    bool farewell_fired_ = false;
    bool farewell_audio_seen_ = false;
    bool farewell_bot_stopped_ = false;
    int64_t farewell_start_ms_ = 0;
    int64_t last_farewell_audio_ms_ = 0;
    int64_t farewell_silence_deadline_ms_ = 0;
    FarewellAction farewell_action_ = FarewellAction::Transfer;
    std::string farewell_target_;

    int tool_result_seq_ = 0;
};

}  // namespace calldesk::ai
