// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/ai_controller.h"

#include "core/crypto.h"

#include <algorithm>
#include <cctype>

#include "core/format.h"
#include "core/json.h"
#include "core/rules/config_rules.h"

namespace calldesk::ai {

namespace {

std::string json_str(const Json& obj, const char* key) {
    if (!obj.is_object()) return std::string();
    const Json* v = obj.find(key);
    return (v && v->is_string()) ? rules::trim(v->as_string()) : std::string();
}

bool all_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

bool hit_list_entry(const std::string& ext, const std::string& entry) {
    const std::string e = rules::trim(entry);
    if (e.empty()) return false;
    const size_t dash = e.find('-');
    if (dash == std::string::npos) return e == ext;
    const std::string a = rules::trim(e.substr(0, dash));
    const std::string b = rules::trim(e.substr(dash + 1));
    if (!all_digits(a) || !all_digits(b) || !all_digits(ext)) return false;
    const long x = std::stol(ext), lo = std::stol(a), hi = std::stol(b);
    return x >= std::min(lo, hi) && x <= std::max(lo, hi);
}

Json error_result(const std::string& message) {
    Json r = Json::object();
    r["status"] = Json("error");
    r["error"] = Json(message);
    return r;
}

Json accepted_result() {
    Json r = Json::object();
    r["status"] = Json("accepted");
    r["transfer_state"] = Json("waiting_for_audio");
    r["message"] = Json(
        "Action accepted. Give the caller a brief farewell before ending the response.");
    return r;
}

Json ignored_result() {
    Json r = Json::object();
    r["status"] = Json("ignored");
    r["reason"] = Json("farewell_action_already_requested");
    return r;
}

}  // namespace

AiController::AiController(CallManager& calls, SettingsStore& settings, Keychain& keychain,
                           ContactRepository& contacts, Clock& clock,
                           TransportFactory transport_factory)
    : calls_(calls),
      settings_(settings),
      keychain_(keychain),
      contacts_(contacts),
      clock_(clock),
      transport_factory_(std::move(transport_factory)) {}

AiController::~AiController() {
    shutting_down_ = true;
    if (session_) session_->set_listener(nullptr);
    if (transport_) transport_->set_listener(nullptr);
    session_.reset();
    transport_.reset();
    flush_retired();
}

void AiController::flush_retired() {
    retired_sessions_.clear();
    retired_transports_.clear();
}

std::string AiController::api_key() const {
    std::string key;
    keychain_.get(keychain_key_from_ref(settings_.get_string("ai.api_key_ref", "keychain://ai.api_key")),
                  key);
    return key;
}

bool AiController::set_api_key(const std::string& key) {
    const std::string ref =
        keychain_key_from_ref(settings_.get_string("ai.api_key_ref", "keychain://ai.api_key"));
    if (rules::trim(key).empty()) return keychain_.remove(ref);
    return keychain_.set(ref, rules::trim(key));
}

bool AiController::has_api_key() const { return !api_key().empty(); }

bool AiController::config_valid(std::string* error) const {
    const std::string endpoint = rules::trim(settings_.get_string("ai.endpoint"));
    if (endpoint.empty()) {
        if (error) *error = "请填写 AI 服务地址";
        return false;
    }
    if (endpoint.rfind("wss://", 0) != 0 && endpoint.rfind("ws://", 0) != 0) {
        if (error) *error = "AI 服务地址需以 wss:// 开头";
        return false;
    }
    if (rules::trim(settings_.get_string("ai.agent_id")).empty()) {
        if (error) *error = "请填写 Agent ID";
        return false;
    }
    if (!has_api_key()) {
        if (error) *error = "请填写 API Key";
        return false;
    }
    return true;
}

std::string AiController::default_handover_target() const {
    return rules::trim(settings_.get_string("ai.handover_target"));
}

std::string AiController::fallback_target() const {
    const std::string fb = rules::trim(settings_.get_string("ai.handover_fallback"));
    return is_valid_dial_number(fb) ? fb : std::string();
}

AiSessionState AiController::session_state() const {
    return session_ ? session_->state() : AiSessionState::Idle;
}

bool AiController::session_active() const { return session_ && session_->active(); }

bool AiController::ensure_session(const CallSnapshot& snap, std::string* error) {
    if (session_) return true;
    if (!config_valid(error)) return false;
    if (!transport_factory_) {
        if (error) *error = "AI 传输层不可用";
        return false;
    }
    AiSessionConfig cfg;
    cfg.endpoint = rules::trim(settings_.get_string("ai.endpoint"));
    cfg.agent_id = rules::trim(settings_.get_string("ai.agent_id"));
    cfg.api_key = api_key();
    cfg.sample_rate_to_server = settings_.get_int("ai.sample_rate_up", 16000);
    cfg.sample_rate_from_server = settings_.get_int("ai.sample_rate_down", 8000);
    cfg.call_id = stable_call_uuid(snap.call_id);  // X-SIP-Call-UUID 与遥测 call.record.call_id 一致
    cfg.caller_number = snap.number;
    if (snap.direction == "in") cfg.room_number = room_number_for_caller(snap.number);
    timeout_to_human_sec_ = 0;
    if (settings_.get_bool("ai.timeout_to_human", true)) {
        timeout_to_human_sec_ = settings_.get_int("ai.timeout_sec", 6);
        if (timeout_to_human_sec_ < 1) timeout_to_human_sec_ = 1;
    }
    cfg.timeout_to_human_sec = timeout_to_human_sec_;
    cfg.ws_reconnect_max = settings_.get_int("ai.ws_reconnect_max", 3);
    // 首句问候语：AI 连接成功后自动发送，可在 AI 接入页配置（空则回退默认 "Hello!"）
    const std::string welcome = rules::trim(settings_.get_string("ai.welcome", ""));
    cfg.first_sentence_text = welcome.empty() ? "Hello!" : welcome;

    transport_ = transport_factory_();
    if (!transport_) {
        if (error) *error = "AI 传输层不可用";
        return false;
    }
    session_ = std::make_unique<AiSession>(*transport_, clock_, cfg);
    session_->set_listener(this);
    transport_->set_listener(session_.get());
    session_call_id_ = snap.call_id;
    downlink_allowed_ = true;
    pending_action_ = PendingAction::None;
    pending_target_.clear();
    fallback_attempted_ = false;
    connect_fallback_tried_ = false;
    std::string err;
    if (!session_->open(&err)) {
        last_error_ = err;
        close_session(1000);
        if (error) *error = err.empty() ? "无法连接 AI 服务" : err;
        return false;
    }
    return true;
}

void AiController::close_session(int code) {
    if (session_) {
        if (flush_cb_) flush_cb_();
        downlink_allowed_ = false;
        session_->set_listener(nullptr);
        session_->close(code);
    }
    if (transport_) transport_->set_listener(nullptr);
    if (cb_depth_ > 0) {
        // 正处于会话回调栈中：延迟析构到回调栈完全退出后（下一次 tick / 关闭），避免 use-after-free
        if (session_) retired_sessions_.push_back(std::move(session_));
        if (transport_) retired_transports_.push_back(std::move(transport_));
    }
    session_.reset();
    transport_.reset();
}

bool AiController::start_ai_on_current_call(std::string* error) {
    const CallSnapshot snap = calls_.snapshot();
    if (!snap.active) {
        if (error) *error = "当前没有通话";
        return false;
    }
    if (snap.state != sip::CallState::Connected) {
        if (error) *error = "通话尚未接通";
        return false;
    }
    calls_.set_ai_mode(true);  // 触发 on_call_changed → 需要时自动建连
    downlink_allowed_ = true;  // 切回 AI 接管：允许重新下发 AI 音频
    if (!session_) {
        // 事件未触发（例如监听未接上）时兜底
        if (!ensure_session(snap, error)) return false;
    }
    return session_ != nullptr;
}

bool AiController::take_over_by_human() {
    if (!calls_.has_active_call()) return false;
    // 人工接管：立即停止向客户播放 AI 音频并清空待播队列（会话保留仅用于实时转写）
    downlink_allowed_ = false;
    if (flush_cb_) flush_cb_();
    if (!keep_ws_for_transcription_) {
        close_session(1000);
        pending_action_ = PendingAction::None;
        calls_.set_ws_connected(false);
        calls_.set_ai_mode(false);
        toast("已切换为人工接管", false);
        return true;
    }
    // PRD 6.2：人工接管时 AI 会话保持连接，继续实时转写；不重建连接
    pending_action_ = PendingAction::None;
    calls_.set_ai_mode(false);
    if (!session_) {
        const CallSnapshot snap = calls_.snapshot();
        if (snap.active && snap.state == sip::CallState::Connected) {
            std::string err;
            if (ensure_session(snap, &err)) {
                calls_.set_ws_connected(true);
            } else {
                toast("AI 连接失败，已保持人工通话", true);
                return false;
            }
        }
    } else {
        calls_.set_ws_connected(true);
    }
    toast("已由人工接管当前通话，AI 保持连接用于实时转写", false);
    return true;
}

bool AiController::request_human_transfer(const std::string& trigger, std::string* error) {
    if (!calls_.has_active_call()) {
        if (error) *error = "当前没有通话";
        return false;
    }
    std::string target = default_handover_target();
    if (target.empty()) target = fallback_target();
    if (target.empty()) {
        if (error) *error = "无可用转人类目标";
        return false;
    }
    calls_.note_transfer_request(trigger.empty() ? "human" : trigger);
    pending_action_ = PendingAction::Transfer;
    pending_target_ = target;
    pending_trigger_ = trigger.empty() ? "human" : trigger;
    fallback_attempted_ = false;
    pending_tool_ = ToolCall{};
    std::string err;
    if (!calls_.blind_transfer(target, &err)) {
        pending_action_ = PendingAction::None;
        pending_target_.clear();
        if (error) *error = err.empty() ? "转接失败" : err;
        return false;
    }
    return true;
}

void AiController::cancel_response() {
    if (session_) session_->cancel_response();
}

bool AiController::push_customer_audio(const std::vector<uint8_t>& pcm) {
    if (!session_ || !session_->uplink_allowed()) return false;
    return session_->send_uplink_audio(pcm);
}

void AiController::tick(int64_t now_ms) {
    if (cb_depth_ == 0) flush_retired();
    if (session_) session_->tick(now_ms);
}

void AiController::shutdown() {
    shutting_down_ = true;
    close_session(1000);
    pending_action_ = PendingAction::None;
}

// ---------------- AiSessionListener ----------------

void AiController::on_ai_state_changed(AiSessionState state) {
    CbScope scope(*this);
    if (state == AiSessionState::Active) {
        calls_.set_ws_connected(true);
        downlink_allowed_ = true;
    } else if (state == AiSessionState::Closed || state == AiSessionState::Idle) {
        calls_.set_ws_connected(false);
        downlink_allowed_ = false;
        if (flush_cb_) flush_cb_();
    }
    AiUiEvent ev;
    ev.type = AiUiEventType::StateChanged;
    ev.state = state;
    emit_ui_event(ev);
}

void AiController::on_ai_ready() {
    CbScope scope(*this);
    calls_.set_ws_connected(true);
    downlink_allowed_ = true;
    AiUiEvent ev;
    ev.type = AiUiEventType::Ready;
    ev.state = AiSessionState::Active;
    emit_ui_event(ev);
}

void AiController::on_ai_audio(const std::vector<uint8_t>& pcm, int sample_rate, int channels) {
    CbScope scope(*this);
    ++audio_frames_down_;
    audio_samples_down_ += static_cast<int>(pcm.size() / 2);
    if (session_ && audio_frames_down_ == 1 && session_->first_audio_ms() >= 0) {
        AiUiEvent ev;
        ev.type = AiUiEventType::Latency;
        ev.latency_ms = session_->first_audio_ms();
        emit_ui_event(ev);
    }
    // 仅 AI 接管且未被打断门控时把下行 TTS 交给媒体层注入远端；
    // 人工接管（会话保留做实时转写）时丢弃下行音频，客户不应听到 AI。
    if (downlink_cb_ && downlink_allowed_ && calls_.ai_active()) {
        downlink_cb_(pcm, sample_rate, channels);
    }
}

void AiController::on_ai_transcript(const std::string& speaker, const std::string& text,
                                    bool is_final) {
    CbScope scope(*this);
    ++transcript_events_;
    AiUiEvent ev;
    ev.type = AiUiEventType::Transcript;
    ev.speaker = speaker;
    ev.text = text;
    ev.is_final = is_final;
    emit_ui_event(ev);
}

void AiController::on_ai_bot_text(const std::string& text) {
    AiUiEvent ev;
    ev.type = AiUiEventType::BotText;
    ev.speaker = "ai";
    ev.text = text;
    ev.is_final = true;
    emit_ui_event(ev);
}

void AiController::finish_tool(const ToolCall& call, const Json& result) {
    last_tool_result_ = result;
    ++tool_result_count_;
    if (session_ && !call.tool_call_id.empty()) {
        session_->complete_tool_call(call, result);
    }
    AiUiEvent ev;
    ev.type = AiUiEventType::ToolResult;
    ev.tool_name = call.function_name;
    ev.payload = result;
    emit_ui_event(ev);
}

void AiController::start_farewell(const ToolCall& call, FarewellAction action,
                                  const std::string& target) {
    pending_action_ = action == FarewellAction::Transfer ? PendingAction::Transfer : PendingAction::HangUp;
    pending_tool_ = call;
    pending_target_ = target;
    finish_tool(call, accepted_result());
    if (session_) session_->begin_farewell(action, target);
}

void AiController::dispatch_tool(const ToolCall& call) {
    calls_.note_tool_call(call.function_name);
    const bool busy = pending_action_ != PendingAction::None ||
                      (session_ && session_->farewell_pending());

    auto fail = [&](const std::string& msg) {
        finish_tool(call, error_result(msg));
    };

    if (call.function_name == kToolTransferToHuman) {
        if (busy) return finish_tool(call, ignored_result());
        std::string target = default_handover_target();
        if (target.empty()) target = fallback_target();
        if (target.empty()) return fail("No transfer targets configured");
        calls_.note_transfer_request("human");
        pending_trigger_ = "human";
        fallback_attempted_ = false;
        start_farewell(call, FarewellAction::Transfer, target);
        return;
    }
    if (call.function_name == kToolTransferToContact) {
        if (busy) return finish_tool(call, ignored_result());
        const std::string q = json_str(call.args, "contact");
        const ContactMatch m = contacts_.resolve_ai_transfer_contact(q);
        if (m.kind != ContactMatch::Kind::Ok) {
            Json r = error_result(m.error);
            if (!m.candidates.empty()) {
                Json arr = Json::array();
                for (const auto& c : m.candidates) arr.push_back(Json(c));
                r["candidates"] = arr;
            }
            return finish_tool(call, r);
        }
        calls_.note_transfer_request("human");
        pending_trigger_ = "human";
        fallback_attempted_ = false;
        start_farewell(call, FarewellAction::Transfer, m.ext);
        return;
    }
    if (call.function_name == kToolTransferToExtension) {
        if (busy) return finish_tool(call, ignored_result());
        const std::string ext = json_str(call.args, "extension");
        if (ext.empty()) return fail("Missing required argument: extension");
        if (!all_digits(ext)) return fail("Extension must contain digits only");
        if (static_cast<int>(ext.size()) < policy_.min_len ||
            static_cast<int>(ext.size()) > policy_.max_len) {
            return fail("Extension length must be between " + std::to_string(policy_.min_len) +
                        " and " + std::to_string(policy_.max_len));
        }
        for (const auto& b : policy_.blocked) {
            if (hit_list_entry(ext, b)) return fail("Extension " + ext + " is blocked by policy");
        }
        if (!policy_.allowed.empty()) {
            bool ok = false;
            for (const auto& a : policy_.allowed) {
                if (hit_list_entry(ext, a)) {
                    ok = true;
                    break;
                }
            }
            if (!ok) return fail("Extension " + ext + " is not allowed by policy");
        }
        calls_.note_transfer_request("extension");
        pending_trigger_ = "extension";
        fallback_attempted_ = false;
        start_farewell(call, FarewellAction::Transfer, ext);
        return;
    }
    if (call.function_name == kToolHangUpCall) {
        if (busy) return finish_tool(call, ignored_result());
        pending_trigger_.clear();
        start_farewell(call, FarewellAction::HangUp, "");
        return;
    }
    finish_tool(call, error_result("Unknown client tool function: " + call.raw_function_name));
}

void AiController::on_ai_tool_call(const ToolCall& call) {
    CbScope scope(*this);
    dispatch_tool(call);
}

void AiController::on_ai_farewell_complete(FarewellAction action, const std::string& target) {
    CbScope scope(*this);
    if (action == FarewellAction::HangUp) {
        pending_action_ = PendingAction::None;
        pending_target_.clear();
        std::string err;
        if (!calls_.hangup_as_ai(&err)) {
            toast("AI 挂断失败：" + err, true);
        }
        return;
    }
    const std::string dest = target.empty() ? pending_target_ : target;
    if (dest.empty()) {
        handle_transfer_failed(0, dest);
        return;
    }
    pending_target_ = dest;
    std::string err;
    if (!calls_.blind_transfer(dest, &err)) {
        handle_transfer_failed(0, dest);
    }
}

void AiController::handle_transfer_failed(int sip_code, const std::string& target) {
    (void)target;
    // 先尝试兜底号码一次
    const std::string fb = fallback_target();
    if (!fallback_attempted_ && !fb.empty() && fb != pending_target_) {
        fallback_attempted_ = true;
        pending_target_ = fb;
        std::string err;
        if (calls_.blind_transfer(fb, &err)) return;  // 等 NOTIFY 结果再决定
    }
    // 兜底仍失败：恢复 AI 接待并回传失败结果
    pending_action_ = PendingAction::None;
    pending_target_.clear();
    if (session_) session_->resume_after_failed_transfer();
    Json r = error_result("transfer_failed");
    r["sip_code"] = Json(sip_code);
    r["status"] = Json("error");
    finish_tool(pending_tool_, r);
    toast("AI 转接失败，已恢复 AI 接待", true);
}

void AiController::on_ai_timeout_to_human() {
    CbScope scope(*this);
    if (pending_action_ != PendingAction::None) return;
    std::string target = default_handover_target();
    if (target.empty()) target = fallback_target();
    if (target.empty()) {
        toast("AI 无响应且无可用转人工目标，通话结束", true);
        calls_.hangup_with_end_reason("error");
        return;
    }
    calls_.note_transfer_request("human");
    pending_action_ = PendingAction::Transfer;
    pending_target_ = target;
    pending_trigger_ = "human";
    fallback_attempted_ = false;
    pending_tool_ = ToolCall{};
    std::string err;
    if (!calls_.blind_transfer(target, &err)) handle_transfer_failed(0, target);
}

void AiController::on_ai_failed(const std::string& reason) {
    CbScope scope(*this);
    if (shutting_down_) return;
    last_error_ = reason;
    {
        AiUiEvent ev;
        ev.type = AiUiEventType::Failed;
        ev.error = reason;
        emit_ui_event(ev);
    }
    calls_.set_ws_connected(false);
    if (reason == "backend_disconnected") {
        toast("AI 连接中断，通话已结束", true);
        if (calls_.has_active_call()) calls_.hangup_with_end_reason("backend_disconnected");
        return;
    }
    if (reason == "connect_failed") {
        // ws 建连失败：有转人工目标则转人工，否则按 ai_unavailable_no_target 结束
        std::string target = default_handover_target();
        if (target.empty()) target = fallback_target();
        if (!target.empty() && calls_.has_active_call() && !connect_fallback_tried_) {
            connect_fallback_tried_ = true;
            calls_.note_transfer_request("human");
            pending_action_ = PendingAction::Transfer;
            pending_target_ = target;
            pending_trigger_ = "human";
            fallback_attempted_ = false;
            pending_tool_ = ToolCall{};
            std::string err;
            if (calls_.blind_transfer(target, &err)) return;
            handle_transfer_failed(0, target);
            return;
        }
        toast("AI 服务不可用，通话已结束", true);
        if (calls_.has_active_call()) calls_.hangup_with_end_reason("ai_unavailable_no_target");
        return;
    }
    toast("AI 会话异常，通话已结束", true);
    if (calls_.has_active_call()) calls_.hangup_with_end_reason("error");
}

void AiController::on_ai_barge_in() {
    // PRD 7.3.10：打断后停止下发 AI 音频、清空发送队列；新一轮响应开始后恢复
    downlink_allowed_ = false;
    if (flush_cb_) flush_cb_();
    AiUiEvent ev;
    ev.type = AiUiEventType::BargeIn;
    emit_ui_event(ev);
}

void AiController::on_ai_response_started() {
    downlink_allowed_ = true;
}

void AiController::on_ai_log(const std::string& message) { (void)message; }

// ---------------- CallManagerListener ----------------

void AiController::on_call_changed(const CallSnapshot& snapshot) {
    if (ui_) ui_->on_call_changed(snapshot);
    const bool need_session =
        snapshot.ai_active || (keep_ws_for_transcription_ && snapshot.ws_requested);
    if (snapshot.active && snapshot.state == sip::CallState::Connected && need_session &&
        !session_ && snapshot.call_id != session_call_id_ && snapshot.call_id != failed_call_id_) {
        std::string err;
        if (!ensure_session(snapshot, &err)) {
            failed_call_id_ = snapshot.call_id;
            last_error_ = err;
            toast("AI 接管失败：" + err, true);
        }
    }
}

void AiController::on_incoming_call(const CallSnapshot& snapshot) {
    if (ui_) ui_->on_incoming_call(snapshot);
}

void AiController::on_call_ended(const CallRecord& record, bool transferred) {
    close_session(1000);
    if (cb_depth_ == 0) flush_retired();
    pending_action_ = PendingAction::None;
    pending_target_.clear();
    if (ui_) ui_->on_call_ended(record, transferred);
}

void AiController::on_transfer_progress(sip::TransferOutcome outcome, int sip_code,
                                        const std::string& target) {
    if (outcome == sip::TransferOutcome::Failed && pending_action_ == PendingAction::Transfer) {
        handle_transfer_failed(sip_code, target);
    } else if (outcome == sip::TransferOutcome::Succeeded) {
        pending_action_ = PendingAction::None;
    }
    if (ui_) ui_->on_transfer_progress(outcome, sip_code, target);
}

void AiController::on_consult_state(sip::CallState state, int sip_code) {
    if (ui_) ui_->on_consult_state(state, sip_code);
}

void AiController::on_toast(const std::string& message, bool is_error) {
    if (ui_) ui_->on_toast(message, is_error);
}

void AiController::on_missed_call_reminder(const CallSnapshot& snapshot) {
    if (ui_) ui_->on_missed_call_reminder(snapshot);
}

}  // namespace calldesk::ai
