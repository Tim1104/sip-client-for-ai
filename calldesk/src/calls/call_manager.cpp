// SPDX-License-Identifier: GPL-3.0-or-later
#include "calls/call_manager.h"

#include "core/json.h"

#include <algorithm>

#include "core/call_types.h"
#include "core/crypto.h"
#include "core/format.h"
#include "core/rules/config_rules.h"

namespace calldesk {

CallManager::CallManager(sip::ISipEngine& sip, CallRecordRepository& records, Database& db,
                         SettingsStore* settings, Clock& clock)
    : sip_(sip), records_(records), db_(db), settings_(settings), clock_(clock) {
    sip_.set_listener(this);
}

CallManager::~CallManager() { sip_.set_listener(nullptr); }

std::string CallManager::agent_ext_for(const std::string& account_id) const {
    const sip::Account* acc = sip_.account(account_id);
    if (!acc) return "";
    // 坐席分机：优先账号 user；非纯数字时取 display
    if (is_extension_number(acc->username)) return acc->username;
    return acc->display.empty() ? acc->username : acc->display;
}

void CallManager::fill_contact(CallRecord& r, const std::string& number) {
    if (number.empty()) return;
    auto rows = db_.query_rows(
        "SELECT id, name FROM contacts WHERE number = ? ORDER BY updated_at DESC LIMIT 1;",
        {SqlValue::text(number)});
    if (!rows.empty() && rows[0].size() >= 2) {
        r.contact_id = rows[0][0].as_text();
        r.contact_name = rows[0][1].as_text();
    }
}

CallSnapshot CallManager::snapshot() const {
    CallSnapshot s;
    s.active = active_;
    s.call_id = call_id_;
    s.record_id = call_id_;
    s.direction = direction_;
    s.number = display_number_;
    s.contact_id = record_.contact_id;
    s.contact_name = record_.contact_name;
    s.account_id = record_.account_id;
    if (const sip::Account* acc = sip_.account(record_.account_id)) s.account_name = acc->name;
    s.state = info_.state;
    s.muted = muted_;
    s.held = held_;
    s.recording = recording_;
    s.ai_active = ai_active_;
    s.ai_involved = ai_involved_;
    s.ws_connected = ws_connected_;
    s.ws_requested = ws_requested_;
    s.transfer_target = transfer_target_;
    s.consult_target = consult_target_;
    s.consult_state = consult_state_;
    s.started_at_ms = started_at_ms_;
    s.connected_at_ms = connected_at_ms_;
    s.ended_at_ms = ended_at_ms_;
    s.sip_call_id = record_.call_id;
    s.prior_call_count = prior_call_count_;
    s.info = info_;
    return s;
}

void CallManager::emit_changed() {
    if (listener_) listener_->on_call_changed(snapshot());
}

void CallManager::on_registration_changed(const std::string& account_id,
                                          const sip::RegRuntime& rt) {
    if (forward_) forward_->on_registration_changed(account_id, rt);
}

void CallManager::begin_incoming(const sip::CallInfo& call) {
    active_ = true;
    incoming_ = true;
    answered_ = false;
    rejected_by_user_ = false;
    timed_out_ = false;
    muted_ = false;
    held_ = false;
    recording_ = false;
    ai_active_ = false;
    ai_involved_ = false;
    ws_connected_ = false;
    ws_requested_ = false;
    pending_ai_mode_ = false;
    transfer_in_progress_ = false;
    transferred_ = false;
    connected_at_ms_ = 0;
    ended_at_ms_ = 0;
    ai_started_at_ms_ = 0;
    ai_accum_ms_ = 0;
    transfer_target_.clear();
    consult_target_.clear();
    consult_state_ = sip::CallState::Idle;
    call_id_ = call.call_id;
    direction_ = "in";
    display_number_ = call.peer_number;
    info_ = call;
    info_.state = sip::CallState::Incoming;
    started_at_ms_ = call.created_at_ms > 0 ? call.created_at_ms : now_ms();
    prior_call_count_ = records_.count_by_number(call.peer_number);

    record_ = CallRecord{};
    record_.id = call.call_id;
    record_.call_id = call.sip_call_id;
    record_.direction = "in";
    record_.number = call.peer_number;
    record_.number_masked = mask_phone(call.peer_number);
    record_.result = "missed";  // 临时值：振铃中若进程退出，由启动恢复定稿为 interrupted
    record_.started_at = started_at_ms_;
    record_.ended_at = 0;
    record_.account_id = call.account_id;
    record_.agent_ext = agent_ext_for(call.account_id);
    record_.created_at = started_at_ms_;
    record_.attempt_key = uuid_v4();
    const sip::Account* acc = sip_.account(call.account_id);
    if (is_internal_call(call.peer_number, acc ? acc->type : "")) {
        record_.caller_kind = "extension";
    } else {
        const CallerIdent ident = parse_caller_ident(call.peer_number);
        record_.caller_kind = ident.kind == CallerKind::External ? "external" : "unknown";
    }
    record_.called = call.to_number;
    fill_contact(record_, call.peer_number);
    records_.insert(record_);
}

void CallManager::begin_outbound(const sip::CallInfo& call) {
    active_ = true;
    incoming_ = false;
    answered_ = false;
    rejected_by_user_ = false;
    timed_out_ = false;
    muted_ = false;
    held_ = false;
    recording_ = false;
    ai_active_ = false;
    ai_involved_ = false;
    ws_connected_ = false;
    ws_requested_ = false;
    transfer_in_progress_ = false;
    transferred_ = false;
    connected_at_ms_ = 0;
    ended_at_ms_ = 0;
    ai_started_at_ms_ = 0;
    ai_accum_ms_ = 0;
    transfer_target_.clear();
    consult_target_.clear();
    consult_state_ = sip::CallState::Idle;
    prior_call_count_ = records_.count_by_number(pending_number_);
    call_id_ = call.call_id;
    direction_ = "out";
    display_number_ = pending_number_;
    info_ = call;
    started_at_ms_ = call.created_at_ms > 0 ? call.created_at_ms : now_ms();

    const sip::Account* acc = sip_.account(call.account_id);
    record_ = CallRecord{};
    record_.id = call.call_id;
    record_.call_id = call.sip_call_id;
    record_.direction = "out";
    record_.number = pending_number_;
    record_.number_masked = mask_phone(pending_number_);
    record_.result = "unanswered";
    record_.started_at = started_at_ms_;
    record_.ended_at = 0;
    record_.account_id = call.account_id;
    record_.agent_ext = agent_ext_for(call.account_id);
    record_.created_at = started_at_ms_;
    record_.attempt_key = uuid_v4();
    record_.called = apply_outbound_prefix(pending_number_, acc ? acc->prefix : "");
    // 内线判定（PRD Q27）：被叫为纯 3–6 位分机号，或线路类型为内线中继
    record_.caller_kind = is_internal_call(pending_number_, acc ? acc->type : "") ? "extension" : "external";
    fill_contact(record_, pending_number_);
    records_.insert(record_);
}

bool CallManager::dial(const std::string& account_id, const std::string& raw_number,
                       std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (active_) return fail("当前有通话进行中");
    const std::string number = sanitize_dial_input(raw_number);
    if (!is_valid_dial_number(number)) return fail("请输入号码");
    const sip::Account* acc = sip_.account(account_id);
    if (!acc) return fail("请选择外呼线路");
    if (!acc->enabled) return fail("线路未启用，无法呼叫");
    if (!sip_.is_registered(account_id)) return fail("线路未注册，无法呼叫");
    if (sip_.active_call_count() > 0) return fail("当前有通话进行中");

    pending_outbound_ = true;
    pending_number_ = number;
    pending_account_id_ = account_id;
    std::string err;
    const std::string id = sip_.dial(account_id, number, &err);
    pending_outbound_ = false;
    if (id.empty()) {
        pending_number_.clear();
        pending_account_id_.clear();
        return fail(err.empty() ? "呼叫失败" : err);
    }
    if (!active_) {
        // 适配器未同步回调 Dialing：主动建立记录
        const sip::CallInfo* info = sip_.call(id);
        if (info) {
            begin_outbound(*info);
        }
    }
    emit_changed();
    return true;
}

bool CallManager::answer_incoming(bool ai_mode, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!active_ || !incoming_) return fail("当前没有来电");
    if (answered_) return fail("来电已接听");
    if (info_.state != sip::CallState::Incoming) return fail("当前没有来电");
    if (ai_mode && !ai_available_) return fail("AI 未配置或未连接，无法由 AI 接听");
    if (!sip_.answer(call_id_)) return fail("接听失败");
    // 来电接听（人工或 AI）都建立 ws 用于实时转写（PRD 6.2 / 6.3）
    ws_requested_ = true;
    if (ai_mode) {
        // 自动 AI 接听：此时通话尚未接通（answered_ == false），set_ai_mode 会因前置条件
        // 失败；改为记录意图，待 handle_connected（真正接通）时再激活 AI 模式。
        if (!set_ai_mode(true)) pending_ai_mode_ = true;
    } else {
        emit_changed();
    }
    return true;
}

bool CallManager::reject_incoming(std::string* error) {
    if (!active_ || !incoming_ || answered_ || info_.state != sip::CallState::Incoming) {
        if (error) *error = "当前没有可拒接的来电";
        return false;
    }
    rejected_by_user_ = true;
    if (!sip_.reject(call_id_)) {
        rejected_by_user_ = false;
        if (error) *error = "拒接失败";
        return false;
    }
    return true;
}

bool CallManager::hangup(std::string* error) {
    if (!active_) {
        if (error) *error = "当前没有通话";
        return false;
    }
    if (!sip_.hangup(call_id_)) {
        if (error) *error = "挂断失败";
        return false;
    }
    return true;
}

bool CallManager::hangup_with_end_reason(const std::string& end_reason, std::string* error) {
    if (!active_) {
        if (error) *error = "当前没有通话";
        return false;
    }
    override_end_reason_ = end_reason;
    if (!sip_.hangup(call_id_)) {
        override_end_reason_.clear();
        if (error) *error = "挂断失败";
        return false;
    }
    return true;
}

void CallManager::note_tool_call(const std::string& tool_name) {
    if (!active_ || tool_name.empty()) return;
    Json j;
    if (!Json::parse(record_.tool_calls_json, j) || !j.is_object()) j = Json::object();
    int64_t n = 0;
    if (const Json* v = j.find(tool_name); v && v->is_number()) n = v->as_int();
    j[tool_name] = Json(n + 1);
    record_.tool_calls_json = j.dump();
    records_.update(record_);
}

void CallManager::note_transfer_request(const std::string& trigger) {
    if (!active_) return;
    record_.transfer_requested = true;
    record_.transfer_trigger = trigger.empty() ? "human" : trigger;
    record_.transfer_method = "refer";
    records_.update(record_);
}

bool CallManager::toggle_mute() { return set_mute(!muted_); }

bool CallManager::set_mute(bool mute) {
    if (!active_ || !answered_) return false;
    if (!sip_.set_mute(call_id_, mute)) return false;
    muted_ = mute;
    emit_changed();
    return true;
}

bool CallManager::toggle_hold() { return set_hold(!held_); }

bool CallManager::set_hold(bool hold) {
    if (!active_ || !answered_) return false;
    if (transfer_in_progress_) return false;
    if (!sip_.set_hold(call_id_, hold)) return false;
    held_ = hold;
    emit_changed();
    return true;
}

bool CallManager::validate_transfer_target(const std::string& raw, std::string& target,
                                           std::string* error) const {
    target = rules::trim(raw);
    if (target.empty()) {
        if (error) *error = "请输入转接目标";
        return false;
    }
    if (!is_valid_dial_number(target)) {
        if (error) *error = "转接目标格式不正确";
        return false;
    }
    const sip::Account* acc = sip_.account(record_.account_id);
    if (acc) {
        if (target == acc->username ||
            (is_extension_number(acc->username) && target == acc->username)) {
            if (error) *error = "不能转接给自己";
            return false;
        }
    }
    return true;
}

bool CallManager::blind_transfer(const std::string& target_raw, std::string* error) {
    if (!active_ || !answered_) {
        if (error) *error = "当前没有可转接的通话";
        return false;
    }
    if (info_.state != sip::CallState::Connected && info_.state != sip::CallState::Held) {
        if (error) *error = "当前通话状态无法转接";
        return false;
    }
    if (transfer_in_progress_) {
        if (error) *error = "正在转接中";
        return false;
    }
    std::string target;
    if (!validate_transfer_target(target_raw, target, error)) return false;
    if (!sip_.blind_transfer(call_id_, target)) {
        if (error) *error = "当前通话状态无法转接";
        return false;
    }
    transfer_in_progress_ = true;
    transfer_target_ = target;
    record_.transfer_requested = true;
    if (record_.transfer_trigger.empty()) record_.transfer_trigger = "human";
    record_.transfer_method = "refer";
    record_.transfer_target = target;
    record_.transfer_result = "requesting";
    record_.transfer_attempts += 1;
    records_.update(record_);
    emit_changed();
    return true;
}

bool CallManager::start_attended_transfer(const std::string& target_raw, std::string* error) {
    if (!active_ || !answered_) {
        if (error) *error = "当前没有可转接的通话";
        return false;
    }
    if (transfer_in_progress_ || consult_state_ != sip::CallState::Idle) {
        if (error) *error = "转接或咨询已在进行中";
        return false;
    }
    if (info_.state != sip::CallState::Connected) {
        if (error) *error = "当前通话状态无法发起咨询转";
        return false;
    }
    std::string target;
    if (!validate_transfer_target(target_raw, target, error)) return false;
    std::string err;
    if (!sip_.start_attended_transfer(call_id_, target, &err)) {
        if (error) *error = err.empty() ? "咨询转发起失败" : err;
        return false;
    }
    consult_target_ = target;
    consult_state_ = sip::CallState::Dialing;
    record_.transfer_requested = true;
    record_.transfer_trigger = "human";
    record_.transfer_method = "refer";
    record_.transfer_target = target;
    record_.transfer_result = "consulting";
    record_.transfer_attempts += 1;
    records_.update(record_);
    emit_changed();
    return true;
}

bool CallManager::complete_attended_transfer(std::string* error) {
    if (!active_ || consult_state_ != sip::CallState::Connected) {
        if (error) *error = "被咨询方尚未接听";
        return false;
    }
    if (!sip_.complete_attended_transfer(call_id_)) {
        if (error) *error = "完成转接失败";
        return false;
    }
    transfer_in_progress_ = true;
    transfer_target_ = consult_target_;
    record_.transfer_target = consult_target_;
    record_.transfer_result = "in_progress";
    records_.update(record_);
    return true;
}

bool CallManager::cancel_attended_transfer(std::string* error) {
    if (!active_ || consult_state_ == sip::CallState::Idle) {
        if (error) *error = "当前没有进行中的咨询";
        return false;
    }
    if (!sip_.cancel_attended_transfer(call_id_)) {
        if (error) *error = "取消咨询失败";
        return false;
    }
    consult_target_.clear();
    consult_state_ = sip::CallState::Idle;
    record_.transfer_result = "cancelled";
    records_.update(record_);
    emit_changed();
    return true;
}

bool CallManager::set_ai_mode(bool ai_on) {
    if (!active_ || !answered_) return false;
    if (ai_on == ai_active_) return true;
    const int64_t now = now_ms();
    if (ai_on) {
        ai_active_ = true;
        ai_involved_ = true;
        ai_started_at_ms_ = now;
        ws_requested_ = true;
    } else {
        if (ai_started_at_ms_ > 0) {
            ai_accum_ms_ += std::max<int64_t>(0, now - ai_started_at_ms_);
        }
        ai_started_at_ms_ = 0;
        ai_active_ = false;
    }
    record_.ai_involved = ai_involved_;
    records_.update(record_);
    emit_changed();
    return true;
}

void CallManager::set_ws_connected(bool connected) {
    if (ws_connected_ == connected) return;
    ws_connected_ = connected;
    emit_changed();
}

bool CallManager::set_recording(bool on) {
    if (!active_) return false;
    if (recording_ == on) return true;
    recording_ = on;
    emit_changed();
    return true;
}

void CallManager::handle_connected() {
    held_ = false;
    if (answered_) return;
    answered_ = true;
    connected_at_ms_ = info_.connected_at_ms > 0 ? info_.connected_at_ms : now_ms();
    record_.ring_sec = static_cast<int>(
        std::max<int64_t>(0, (connected_at_ms_ - started_at_ms_) / 1000));
    record_.result = "answered";
    records_.update(record_);
    // 自动 AI 接听：接通前因 answered_==false 未能置 ai_active，此处补激活（PRD 6.3）
    if (pending_ai_mode_) {
        pending_ai_mode_ = false;
        set_ai_mode(true);
    }
}

void CallManager::finalize_record(const sip::CallInfo& call, int64_t now_arg) {
    const int64_t ended = call.ended_at_ms > 0 ? call.ended_at_ms : now_arg;
    const bool connected = connected_at_ms_ > 0;
    const bool transfer_ok = transferred_ || call.end_reason == "transferred";

    ended_at_ms_ = ended;
    record_.ended_at = ended;
    record_.sip_final_status = call.sip_final_status;
    record_.duration_sec =
        connected ? static_cast<int>(std::max<int64_t>(0, (ended - connected_at_ms_) / 1000)) : 0;
    if (connected) {
        record_.ring_sec = static_cast<int>(
            std::max<int64_t>(0, (connected_at_ms_ - started_at_ms_) / 1000));
    }
    if (ai_started_at_ms_ > 0) {
        ai_accum_ms_ += std::max<int64_t>(0, ended - ai_started_at_ms_);
        ai_started_at_ms_ = 0;
    }
    record_.ai_involved = ai_involved_;
    record_.ai_duration_sec = static_cast<int>(ai_accum_ms_ / 1000);

    std::string outcome;
    std::string end_reason;
    CallResult result = CallResult::Answered;

    if (transfer_ok) {
        result = CallResult::Transferred;
        outcome = "transferred";
        end_reason = "transferred";
        record_.transfer_requested = true;
        record_.transfer_result = "success";
        if (!transfer_target_.empty()) record_.transfer_target = transfer_target_;
        if (record_.transfer_method.empty()) record_.transfer_method = "refer";
    } else if (!connected) {
        if (incoming_) {
            // 拒接 / 未接（含振铃超时）：outcome 归为 rejected；end_reason 不适用
            outcome = "rejected";
            end_reason.clear();
            result = rejected_by_user_ ? CallResult::Rejected : CallResult::Missed;
        } else {
            const int code = call.sip_final_status;
            end_reason.clear();
            if (code == 486 || code == 600 || code == 603) {
                result = CallResult::Rejected;
                outcome = "rejected";
            } else if (code == 0 || code == 408 || code == 480 || code == 487) {
                // 呼出无应答/超时/取消（Q43 默认：结果未接听；outcome 归 failed）
                result = CallResult::Unanswered;
                outcome = "failed";
            } else {
                result = CallResult::Failed;
                outcome = "failed";
                end_reason = "error";
            }
        }
        if (transfer_in_progress_) record_.transfer_result = "failed";
    } else {
        outcome = "completed";
        if (incoming_) {
            if (!override_end_reason_.empty()) {
                end_reason = override_end_reason_;
            } else {
                end_reason = call.end_reason.empty() ? "caller_hangup" : call.end_reason;
            }
            if (end_reason == "backend_disconnected" || end_reason == "setup_error" ||
                end_reason == "error") {
                // AI 失败回退：结果归 failed（PRD 7.3.11）
                outcome = "failed";
                result = CallResult::Failed;
                if (record_.failure_stage.empty()) record_.failure_stage = "in_call";
            } else if (end_reason == "ai_unavailable_redirected" ||
                       end_reason == "ai_unavailable_no_target") {
                // AI 不可用（建连失败）：结果归 rejected（PRD 7.3.11）
                outcome = "rejected";
                result = CallResult::Rejected;
            } else if (end_reason == "ai_hangup") {
                // AI 主动挂断：completed，结果仍记为 AI 已处理
                result = (ai_involved_ || ai_active_) ? CallResult::AiDone : CallResult::Answered;
            } else {
                result = (ai_active_ && ai_involved_) ? CallResult::AiDone : CallResult::Answered;
            }
        } else {
            // 呼出接通后的正常结束：caller_hangup/ai_hangup 不适用于呼出（Q43 默认置空）
            end_reason.clear();
            result = CallResult::Answered;
        }
        if (held_) held_ = false;
    }

    record_.result = to_string(result);
    record_.outcome = outcome;
    record_.end_reason = end_reason;
    if (outcome == "failed" && record_.failure_stage.empty()) {
        record_.failure_stage = connected ? "in_call" : "answer";
    }
    records_.update(record_);
}

void CallManager::handle_ended(const sip::CallInfo& call) {
    if (!active_) return;
    finalize_record(call, now_ms());
    active_ = false;
    ws_requested_ = false;
    pending_ai_mode_ = false;
    transfer_in_progress_ = false;
    override_end_reason_.clear();
    consult_state_ = sip::CallState::Idle;
    consult_target_.clear();
    const bool missed_timeout = incoming_ && !answered_ && !rejected_by_user_ && timed_out_;
    const CallRecord final_record = record_;
    const bool was_transferred = final_record.result == "transferred";
    const CallSnapshot final_snap = snapshot();
    if (listener_) {
        listener_->on_call_ended(final_record, was_transferred);
        if (missed_timeout) listener_->on_missed_call_reminder(final_snap);
    }
}

void CallManager::on_incoming_call(const sip::CallInfo& call) {
    if (active_) return;  // 单活动通话（Q13）：引擎侧多余来电回 486
    begin_incoming(call);
    emit_changed();
    if (listener_) listener_->on_incoming_call(snapshot());

    // 自动接待策略（PRD 6.3）：AI 自动接待 > 来电自动接听（人工）
    const sip::Account* acc = sip_.account(call.account_id);
    const bool global_ai_auto =
        settings_ && settings_->get_bool("ai.auto_answer_incoming");
    const bool ai_auto = ai_available_ && ((acc && acc->ai_auto_receive) || global_ai_auto);
    const bool human_auto = acc && acc->auto_answer;
    std::string err;
    if (ai_auto) {
        if (!answer_incoming(true, &err) && !human_auto) {
            if (listener_) listener_->on_toast(err, true);
        }
    } else if (human_auto) {
        answer_incoming(false, &err);
    }
}

void CallManager::on_call_state_changed(const sip::CallInfo& call) {
    if (!active_) {
        // 呼出：engine.dial 同步回调 Dialing（此时 dial() 尚未返回）
        if (pending_outbound_ && call.direction == "out" &&
            (call.state == sip::CallState::Dialing || call.state == sip::CallState::Ringing)) {
            begin_outbound(call);
            emit_changed();
        }
        return;
    }
    if (call.call_id != call_id_) return;
    info_ = call;
    switch (call.state) {
        case sip::CallState::Connected:
            handle_connected();
            held_ = false;
            emit_changed();
            break;
        case sip::CallState::Held:
            held_ = true;
            emit_changed();
            break;
        case sip::CallState::Transferring:
            transfer_in_progress_ = true;
            if (!call.transfer_target.empty()) {
                transfer_target_ = call.transfer_target;
                record_.transfer_target = call.transfer_target;
            }
            emit_changed();
            break;
        case sip::CallState::Ended:
            handle_ended(call);
            break;
        case sip::CallState::Dialing:
        case sip::CallState::Ringing:
        case sip::CallState::Incoming:
            emit_changed();
            break;
        default:
            break;
    }
}

void CallManager::on_transfer_progress(const std::string& call_id, sip::TransferOutcome outcome,
                                       int sip_code, const std::string& target) {
    if (!active_ || call_id != call_id_) return;
    if (outcome == sip::TransferOutcome::InProgress) {
        transfer_in_progress_ = true;
        record_.transfer_result = "in_progress";
        records_.update(record_);
    } else if (outcome == sip::TransferOutcome::Succeeded) {
        transfer_in_progress_ = false;
        transferred_ = true;
        transfer_target_ = target;
        record_.transfer_target = target;
        record_.transfer_result = "success";
        records_.update(record_);
    } else if (outcome == sip::TransferOutcome::Failed) {
        transfer_in_progress_ = false;
        transferred_ = false;
        transfer_target_.clear();
        record_.transfer_target.clear();
        record_.transfer_result = "failed";
        records_.update(record_);
    }
    if (listener_) listener_->on_transfer_progress(outcome, sip_code, target);
    emit_changed();
}

void CallManager::on_consult_state_changed(const std::string& call_id, sip::CallState state,
                                           int sip_code) {
    if (!active_ || call_id != call_id_) return;
    consult_state_ = state;
    if (state == sip::CallState::Idle) consult_target_.clear();
    if (listener_) listener_->on_consult_state(state, sip_code);
    emit_changed();
}

void CallManager::tick(int64_t now_ms) {
    sip_.tick(now_ms);
    if (!active_ || answered_) return;
    if (incoming_) {
        if (info_.state == sip::CallState::Incoming &&
            now_ms - started_at_ms_ >= kIncomingRingTimeoutMs) {
            timed_out_ = true;
            sip_.reject(call_id_);
        }
    } else if (info_.state == sip::CallState::Dialing ||
               info_.state == sip::CallState::Ringing) {
        if (now_ms - started_at_ms_ >= kOutgoingDialTimeoutMs) {
            sip_.hangup(call_id_);
        }
    }
}

}  // namespace calldesk
