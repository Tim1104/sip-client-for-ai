// SPDX-License-Identifier: GPL-3.0-or-later
// Mock SIP 引擎：无 PJSIP / 无网络环境下驱动注册、呼入/呼出、保持、转接（REFER）全流程与自动化测试。
// 不发送任何真实报文；所有状态变化由 tick(now_ms) 驱动，时间基准由调用方提供。
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "sip/account_rules.h"
#include "sip/registration.h"
#include "sip/sip_engine.h"

namespace calldesk::sip {

struct MockSipConfig {
    int register_latency_ms = 20;
    bool reg_require_auth = true;  // 首次 REGISTER 返回 401，带鉴权重发后 200
    int reg_fail_code = 0;         // 非 0：注册返回该 SIP 状态码（0 = 成功）
    int reg_fail_times = 0;        // 前 N 次注册失败后成功
    int register_fail_code_custom = 0;  // 配合 reg_fail_times 使用的失败码（0=超时）
    int dial_ring_ms = 100;
    int dial_connect_ms = 300;     // 从 Ringing 到 Connected（Mock 自动应答对端）
    bool async_answer = false;     // true：answer() 不立即置 Connected，模拟真实 PJSIP 的异步 onCallState 回调
    int answer_connect_ms = 20;    // async_answer 下从 answer 到 Connected 的延迟
    bool auto_progress_calls = true;
    int transfer_accepted_ms = 30; // 202 Accepted 延迟
    int transfer_notify_ms = 80;   // NOTIFY 结果延迟（相对 accepted）
    bool transfer_fail = false;
    int transfer_fail_code = 486;
    bool consult_auto_answer = true;
    int consult_answer_ms = 120;
};

struct RouteInfo {
    std::string host;
    int port = 0;
    std::string transport;
    bool via_proxy = false;
    std::string error;
};

struct RegisterLogEntry {
    std::string account_id;
    int code = 0;            // 模拟的 SIP 响应码（0 = 超时）
    bool with_auth = false;  // 是否携带摘要鉴权
    int expires = 0;
    std::string target_host;
    int target_port = 0;
};

class MockSipEngine : public ISipEngine {
public:
    explicit MockSipEngine(MockSipConfig config = {});

    void set_listener(SipEventListener* listener) override { listener_ = listener; }
    bool upsert_account(const Account& acc, const std::string& password) override;
    bool remove_account(const std::string& account_id) override;
    void set_account_enabled(const std::string& account_id, bool enabled) override;
    TestResult test_connection(const std::string& account_id) override;

    bool is_registered(const std::string& account_id) const override;
    bool has_registered_account() const override;
    RegRuntime registration(const std::string& account_id) const override;
    const Account* account(const std::string& account_id) const override;

    std::string dial(const std::string& account_id, const std::string& raw_number,
                     std::string* error) override;
    bool answer(const std::string& call_id) override;
    bool reject(const std::string& call_id) override;
    bool hangup(const std::string& call_id) override;
    bool set_hold(const std::string& call_id, bool hold) override;
    bool set_mute(const std::string& call_id, bool mute) override;
    bool blind_transfer(const std::string& call_id, const std::string& target) override;
    bool start_attended_transfer(const std::string& call_id, const std::string& target,
                                 std::string* error) override;
    bool complete_attended_transfer(const std::string& call_id) override;
    bool cancel_attended_transfer(const std::string& call_id) override;

    void tick(int64_t now_ms) override;
    const CallInfo* call(const std::string& call_id) const override;
    std::vector<CallInfo> calls() const override;
    int active_call_count() const override;

    // 媒体音频契约（Mock：不产生真实媒体，仅记录注入/抑制状态供联调与单测）
    void set_audio_listener(SipAudioListener* listener) override { audio_listener_ = listener; }
    bool push_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) override;
    void flush_remote_audio(const std::string& call_id) override;
    void set_uplink_suppressed(const std::string& call_id, bool suppressed) override;
    bool send_dtmf(const std::string& call_id, const std::string& digits) override;
    std::vector<SipAudioDevice> audio_devices() const override;
    bool apply_audio_devices(const std::string& input_id, const std::string& output_id,
                             std::string* error = nullptr) override;
    bool start_audio_test(int duration_ms) override;
    SipAudioTestResult audio_test_result() const override;

    // ---- 测试 / 演示控制 ----
    MockSipConfig& config() { return config_; }
    void set_srv_records(const std::string& query_name, std::vector<SrvRecord> records);
    void set_a_record(const std::string& domain, const std::string& host);
    // 模拟一条真实呼入（INVITE）；账号需已注册且启用
    std::string incoming_call(const std::string& account_id, const std::string& from,
                              const std::string& to);
    // 模拟对端在 Dialing/Ringing 阶段拒接或失败（4xx/5xx/6xx）
    bool simulate_call_failure(const std::string& call_id, int sip_code);
    // 模拟对端挂断当前通话
    bool simulate_remote_hangup(const std::string& call_id);
    // 模拟 SIP 媒体 tap 送帧（16 kHz 单声道）：直接按主线程语义回调已注册的音频监听者
    bool simulate_capture_audio(const std::string& call_id, const int16_t* pcm, size_t samples);
    bool simulate_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples);
    const std::vector<int16_t>& injected_audio() const { return injected_audio_; }
    int injected_audio_calls() const { return injected_audio_calls_; }
    int flush_remote_audio_count() const { return flush_remote_count_; }
    bool uplink_suppressed() const { return uplink_suppressed_; }
    const std::vector<std::pair<std::string, std::string>>& sent_dtmf() const { return dtmf_log_; }
    const std::string& selected_input_device() const { return audio_input_; }
    const std::string& selected_output_device() const { return audio_output_; }
    const std::vector<RegisterLogEntry>& register_log() const { return register_log_; }
    RouteInfo route_for_test(const std::string& account_id) const;
    const RouteInfo& last_dial_route() const { return last_dial_route_; }
    const std::string& last_password_for_test(const std::string& account_id) const;
    int64_t now_ms() const { return now_ms_; }

private:
    struct MockAccount {
        Account acc;
        std::string password;
        RegistrationMachine machine;
        RouteInfo route;
    };
    struct PendingRegResponse {
        bool active = false;
        int64_t due_ms = 0;
        int code = 0;
        bool with_auth = false;
        int expires = 0;
        bool dns_failed = false;
        std::string target_host;
        int target_port = 0;
    };
    struct ScheduledEvent {
        int64_t due_ms = 0;
        enum class Kind { DialRinging, DialConnected, TransferAccepted, TransferResult, ConsultRinging, ConsultConnected, AnswerConnect } kind;
        std::string call_id;
        std::string target;
        int code = 0;
    };
    struct ConsultLeg {
        bool active = false;
        std::string target;
        CallState state = CallState::Idle;
        int64_t connected_at_ms = 0;
    };

    void process_account(MockAccount& ma);
    RouteInfo resolve_route(const Account& acc) const;
    CallInfo* find_call(const std::string& call_id);
    const CallInfo* find_call(const std::string& call_id) const;
    void emit_state(CallInfo& call);
    void schedule(int64_t due_ms, ScheduledEvent::Kind kind, const std::string& call_id,
                  const std::string& target = "", int code = 0);
    void process_events(int64_t now_ms);
    std::string new_call_id();

    MockSipConfig config_;
    SipEventListener* listener_ = nullptr;
    SipAudioListener* audio_listener_ = nullptr;
    std::vector<int16_t> injected_audio_;
    int injected_audio_calls_ = 0;
    int flush_remote_count_ = 0;
    bool uplink_suppressed_ = false;
    std::vector<std::pair<std::string, std::string>> dtmf_log_;  // (call_id, digits)
    std::string audio_input_ = "default";
    std::string audio_output_ = "default";
    AudioTestState audio_test_state_ = AudioTestState::Idle;
    int64_t audio_test_end_ms_ = 0;
    int audio_test_level_ = -1;
    bool audio_test_output_ = false;
    std::string audio_test_error_;
    int64_t now_ms_ = 0;
    std::map<std::string, MockAccount> accounts_;
    std::map<std::string, PendingRegResponse> pending_reg_;
    std::map<std::string, int> reg_fail_remaining_;
    std::vector<RegisterLogEntry> register_log_;
    std::map<std::string, std::vector<CallInfo>> calls_;  // call_id → 历史（保留 Ended）
    std::map<std::string, std::vector<ScheduledEvent>> events_;
    std::map<std::string, ConsultLeg> consults_;
    std::map<std::string, std::vector<SrvRecord>> srv_records_;
    std::map<std::string, std::string> a_records_;
    RouteInfo last_dial_route_;
    int call_counter_ = 0;
};

}  // namespace calldesk::sip
