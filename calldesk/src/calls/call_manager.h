// SPDX-License-Identifier: GPL-3.0-or-later
// 通话管理器：编排 SIP 事件、单活动通话状态（PRD 7.2.1/Q13）、外呼/来电/接听/拒接/保持/静音/转接
// 与通话记录落库（PRD 6.1–6.4 / 7.2.2 / 7.3.11）。AI 会话与录音由外层监听事件并按需接入。
#pragma once

#include <cstdint>
#include <string>

#include "core/time_util.h"
#include "records/call_record.h"
#include "records/call_record_repository.h"
#include "sip/sip_engine.h"
#include "sip/sip_types.h"
#include "storage/database.h"
#include "storage/settings.h"

namespace calldesk {

// 来电振铃无应答超时（PRD 6.3 建议 30–45 s）
constexpr int64_t kIncomingRingTimeoutMs = 35000;
// 呼出拨号无响应超时
constexpr int64_t kOutgoingDialTimeoutMs = 60000;

struct CallSnapshot {
    bool active = false;          // 通话进行中（结束后为 false）
    std::string call_id;          // 内部通话 ID（c-xxxxxxxx）
    std::string record_id;
    std::string direction;        // in | out
    std::string number;           // 展示号码（呼出=用户原始输入；呼入=主叫号码）
    std::string contact_id;
    std::string contact_name;
    std::string account_id;
    std::string account_name;
    sip::CallState state = sip::CallState::Idle;
    bool muted = false;
    bool held = false;
    bool recording = false;
    bool ai_active = false;       // AI 接管播报
    bool ai_involved = false;     // 本通是否由 AI 参与过
    bool ws_connected = false;    // AI WebSocket 已连接
    bool ws_requested = false;    // 本通需要 AI WebSocket（AI 接管或人工接听来电做实时转写）
    std::string transfer_target;
    std::string consult_target;
    sip::CallState consult_state = sip::CallState::Idle;
    int64_t started_at_ms = 0;
    int64_t connected_at_ms = 0;
    int64_t ended_at_ms = 0;
    std::string sip_call_id;
    int prior_call_count = 0;     // 该号码历史来电次数（不含本次）
    sip::CallInfo info;
};

class CallManagerListener {
public:
    virtual ~CallManagerListener() = default;
    virtual void on_call_changed(const CallSnapshot& snapshot) = 0;
    virtual void on_incoming_call(const CallSnapshot& snapshot) = 0;
    virtual void on_call_ended(const CallRecord& record, bool transferred) = 0;
    virtual void on_transfer_progress(sip::TransferOutcome outcome, int sip_code,
                                      const std::string& target) = 0;
    virtual void on_consult_state(sip::CallState state, int sip_code) {
        (void)state;
        (void)sip_code;
    }
    virtual void on_toast(const std::string& message, bool is_error) {
        (void)message;
        (void)is_error;
    }
    virtual void on_missed_call_reminder(const CallSnapshot& snapshot) { (void)snapshot; }
};

class CallManager : public sip::SipEventListener {
public:
    CallManager(sip::ISipEngine& sip, CallRecordRepository& records, Database& db,
                SettingsStore* settings, Clock& clock);
    ~CallManager() override;

    void set_listener(CallManagerListener* listener) { listener_ = listener; }
    // 非通话类 SIP 事件（注册状态）转发给外层
    void set_forward_listener(sip::SipEventListener* forward) { forward_ = forward; }

    // AI 会话是否可用（M4 接入后置 true，用于来电自动接待策略）
    void set_ai_available(bool available) { ai_available_ = available; }
    bool ai_available() const { return ai_available_; }

    // ---- 呼叫控制 ----
    bool dial(const std::string& account_id, const std::string& raw_number,
              std::string* error = nullptr);
    bool answer_incoming(bool ai_mode, std::string* error = nullptr);
    bool reject_incoming(std::string* error = nullptr);
    bool hangup(std::string* error = nullptr);
    // 以指定 end_reason 结束通话（如 ai_hangup / backend_disconnected / error）
    bool hangup_with_end_reason(const std::string& end_reason, std::string* error = nullptr);
    bool hangup_as_ai(std::string* error = nullptr) { return hangup_with_end_reason("ai_hangup", error); }
    // 记录一次 AI 工具调用（call_reports.tool_calls 按工具名计数）
    void note_tool_call(const std::string& tool_name);
    // AI 发起转接前写入 transfer_requested / transfer_trigger（human | extension | ...）
    void note_transfer_request(const std::string& trigger);
    bool set_mute(bool mute);
    bool set_hold(bool hold);
    bool toggle_mute();
    bool toggle_hold();

    // ---- 转接（PRD 6.4）----
    bool blind_transfer(const std::string& target, std::string* error = nullptr);
    bool start_attended_transfer(const std::string& target, std::string* error = nullptr);
    bool complete_attended_transfer(std::string* error = nullptr);
    bool cancel_attended_transfer(std::string* error = nullptr);

    // ---- AI / 录音 状态上报（由外层会话/录音管线调用）----
    bool set_ai_mode(bool ai_on);
    void set_ws_connected(bool connected);
    bool set_recording(bool on);
    bool recording() const { return recording_; }
    bool ai_active() const { return ai_active_; }
    bool ws_connected() const { return ws_connected_; }
    bool ws_requested() const { return ws_requested_; }
    bool has_active_call() const { return active_; }
    bool in_transfer() const { return transfer_in_progress_; }
    bool consult_active() const { return consult_state_ != sip::CallState::Idle; }
    const std::string& current_call_id() const { return call_id_; }
    const CallRecord& current_record() const { return record_; }
    CallSnapshot snapshot() const;

    // 定时驱动：引擎 tick + 来电/拨号超时
    void tick(int64_t now_ms);

    // SipEventListener
    void on_registration_changed(const std::string& account_id,
                                 const sip::RegRuntime& rt) override;
    void on_incoming_call(const sip::CallInfo& call) override;
    void on_call_state_changed(const sip::CallInfo& call) override;
    void on_transfer_progress(const std::string& call_id, sip::TransferOutcome outcome,
                              int sip_code, const std::string& target) override;
    void on_consult_state_changed(const std::string& call_id, sip::CallState state,
                                  int sip_code) override;

private:
    void begin_incoming(const sip::CallInfo& call);
    void begin_outbound(const sip::CallInfo& call);
    void handle_connected();
    void handle_ended(const sip::CallInfo& call);
    void finalize_record(const sip::CallInfo& call, int64_t now_ms);
    void fill_contact(CallRecord& r, const std::string& number);
    std::string agent_ext_for(const std::string& account_id) const;
    bool validate_transfer_target(const std::string& raw, std::string& target,
                                  std::string* error) const;
    bool active_within(sip::CallState s) const;
    void emit_changed();
    int64_t now_ms() const { return clock_.now_ms(); }

    sip::ISipEngine& sip_;
    CallRecordRepository& records_;
    Database& db_;
    SettingsStore* settings_;
    Clock& clock_;
    CallManagerListener* listener_ = nullptr;
    sip::SipEventListener* forward_ = nullptr;

    bool ai_available_ = false;

    // 当前通话
    bool active_ = false;
    bool incoming_ = false;
    bool answered_ = false;
    bool rejected_by_user_ = false;
    bool timed_out_ = false;
    bool muted_ = false;
    bool held_ = false;
    bool recording_ = false;
    bool ai_active_ = false;
    bool ai_involved_ = false;
    bool ws_connected_ = false;
    bool ws_requested_ = false;
    bool pending_ai_mode_ = false;  // 自动 AI 接听在接通前无法置 ai_active，接通后补激活
    bool transfer_in_progress_ = false;
    bool transferred_ = false;
    std::string override_end_reason_;
    int64_t started_at_ms_ = 0;
    int64_t connected_at_ms_ = 0;
    int64_t ended_at_ms_ = 0;
    int64_t ai_started_at_ms_ = 0;
    int64_t ai_accum_ms_ = 0;
    int prior_call_count_ = 0;
    std::string call_id_;
    std::string direction_;
    std::string display_number_;
    std::string transfer_target_;
    std::string consult_target_;
    sip::CallState consult_state_ = sip::CallState::Idle;
    sip::CallInfo info_;
    CallRecord record_;

    // 呼出准备上下文（engine.dial 同步回调 Dialing 时使用）
    bool pending_outbound_ = false;
    std::string pending_number_;
    std::string pending_account_id_;
};

}  // namespace calldesk
