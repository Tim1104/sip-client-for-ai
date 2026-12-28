// SPDX-License-Identifier: GPL-3.0-or-later
#include "sip/mock_sip_engine.h"

#include <algorithm>
#include <cstdio>

#include "core/crypto.h"
#include "core/format.h"

namespace calldesk::sip {
namespace {

bool is_active_state(CallState s) {
    return s == CallState::Incoming || s == CallState::Dialing || s == CallState::Ringing ||
           s == CallState::Connected || s == CallState::Held || s == CallState::Transferring;
}

}  // namespace

MockSipEngine::MockSipEngine(MockSipConfig config) : config_(config) {}

std::string MockSipEngine::new_call_id() {
    // c- + 8 位十六进制（PRD 7.2.2）
    char buf[16];
    unsigned v = static_cast<unsigned>(0x9f3a2e71u + static_cast<unsigned>(call_counter_++) * 2654435761u);
    std::snprintf(buf, sizeof(buf), "c-%08x", v);
    return buf;
}

void MockSipEngine::set_srv_records(const std::string& query_name,
                                    std::vector<SrvRecord> records) {
    srv_records_[query_name] = std::move(records);
}

void MockSipEngine::set_a_record(const std::string& domain, const std::string& host) {
    a_records_[domain] = host;
}

RouteInfo MockSipEngine::resolve_route(const Account& acc) const {
    RouteInfo out;
    if (acc.ob_on) {
        SignalTarget proxy = resolve_outbound_target(acc);
        out.host = proxy.host;
        out.port = proxy.port;
        out.transport = proxy.transport;
        out.via_proxy = true;
        if (!proxy.error.empty()) out.error = proxy.error;
        return out;
    }
    if (acc.srv_on && acc.srv_mode != SipMode::Off) {
        const std::string query = srv_query_name(acc.srv_domain, acc.domain, acc.transport);
        auto it = srv_records_.find(query);
        if (it != srv_records_.end() && !it->second.empty()) {
            auto ordered = order_srv_records(it->second, []() { return 0.5; });
            const SrvRecord& pick = ordered.front();
            out.host = pick.target;
            out.port = pick.port;
            out.transport = to_string(acc.transport);
            return out;
        }
        if (acc.srv_mode == SipMode::SrvOnly) {
            out.error = "SIP_DNS_SRV_FAILED";
            return out;
        }
        // 优先 SRV 回退 A 记录
        auto a = a_records_.find(rules::trim(acc.domain));
        if (a != a_records_.end() && !a->second.empty()) {
            out.host = a->second;
            out.port = acc.transport == Transport::Tls ? 5061 : 5060;
            out.transport = to_string(acc.transport);
            return out;
        }
    }
    SignalTarget server = resolve_server_target(acc);
    out.host = server.host;
    out.port = server.port;
    out.transport = server.transport;
    if (!server.error.empty()) out.error = "SIP_SERVER_INVALID";
    return out;
}

bool MockSipEngine::upsert_account(const Account& acc, const std::string& password) {
    auto it = accounts_.find(acc.id);
    if (it == accounts_.end()) {
        MockAccount ma;
        ma.acc = acc;
        ma.password = password;
        ma.machine = RegistrationMachine(acc.id, acc.reg_expires, acc.keepalive);
        ma.route = resolve_route(acc);
        it = accounts_.emplace(acc.id, std::move(ma)).first;
    } else {
        it->second.acc = acc;
        it->second.password = password;
        it->second.machine = RegistrationMachine(acc.id, acc.reg_expires, acc.keepalive);
        it->second.route = resolve_route(acc);
    }
    reg_fail_remaining_[acc.id] = config_.reg_fail_times;
    if (acc.enabled) {
        it->second.machine.enable(now_ms_);
        if (listener_) listener_->on_registration_changed(acc.id, it->second.machine.runtime());
        process_account(it->second);
    } else {
        if (listener_) listener_->on_registration_changed(acc.id, it->second.machine.runtime());
    }
    return true;
}

bool MockSipEngine::remove_account(const std::string& account_id) {
    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) return false;
    pending_reg_[account_id] = PendingRegResponse{};
    accounts_.erase(it);
    return true;
}

void MockSipEngine::set_account_enabled(const std::string& account_id, bool enabled) {
    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) return;
    it->second.acc.enabled = enabled;
    if (enabled) {
        it->second.machine.enable(now_ms_);
        if (listener_) listener_->on_registration_changed(account_id, it->second.machine.runtime());
        process_account(it->second);
    } else {
        it->second.machine.disable(now_ms_);
        pending_reg_[account_id] = PendingRegResponse{};
        // 注销（Expires: 0）
        RegisterLogEntry entry;
        entry.account_id = account_id;
        entry.code = 200;
        entry.expires = 0;
        entry.target_host = it->second.route.host;
        entry.target_port = it->second.route.port;
        register_log_.push_back(entry);
        if (listener_) listener_->on_registration_changed(account_id, it->second.machine.runtime());
    }
}

void MockSipEngine::process_account(MockAccount& ma) {
    const std::string& id = ma.acc.id;
    // 1) 投递到期的注册响应
    auto& pending = pending_reg_[id];
    if (pending.active && pending.due_ms <= now_ms_) {
        const PendingRegResponse resp = pending;
        pending.active = false;
        RegisterLogEntry entry;
        entry.account_id = id;
        entry.code = resp.code;
        entry.with_auth = resp.with_auth;
        entry.expires = resp.expires;
        entry.target_host = resp.target_host;
        entry.target_port = resp.target_port;
        register_log_.push_back(entry);
        ma.machine.on_register_response(now_ms_, resp.code, config_.register_latency_ms, 0);
        if (listener_) listener_->on_registration_changed(id, ma.machine.runtime());
    }
    // 2) 取下一个动作
    for (int guard = 0; guard < 4; ++guard) {
        RegistrationAction action = ma.machine.poll(now_ms_);
        if (action.kind == RegistrationAction::Kind::None) break;
        if (action.kind == RegistrationAction::Kind::SendUnregister) {
            RegisterLogEntry entry;
            entry.account_id = id;
            entry.code = 200;
            entry.expires = 0;
            entry.target_host = ma.route.host;
            entry.target_port = ma.route.port;
            register_log_.push_back(entry);
            break;
        }
        // SendRegister
        if (!ma.route.error.empty()) {
            auto& p = pending_reg_[id];
            p.active = true;
            p.due_ms = now_ms_ + config_.register_latency_ms;
            p.code = 0;
            p.with_auth = action.with_auth;
            p.expires = action.expires;
            p.dns_failed = true;
            p.target_host.clear();
            p.target_port = 0;
            break;
        }
        int code = 200;
        if (!action.with_auth && config_.reg_require_auth) {
            code = 401;
        } else if (reg_fail_remaining_[id] > 0) {
            code = config_.register_fail_code_custom;
            --reg_fail_remaining_[id];
        } else if (config_.reg_fail_code != 0) {
            code = config_.reg_fail_code;
        }
        auto& p = pending_reg_[id];
        p.active = true;
        p.due_ms = now_ms_ + config_.register_latency_ms;
        p.code = code;
        p.with_auth = action.with_auth;
        p.expires = action.expires;
        p.dns_failed = false;
        p.target_host = ma.route.host;
        p.target_port = ma.route.port;
        if (listener_) listener_->on_registration_changed(id, ma.machine.runtime());
        break;
    }
}

void MockSipEngine::tick(int64_t now_ms) {
    if (now_ms < now_ms_) now_ms = now_ms_;
    now_ms_ = now_ms;
    if (audio_test_state_ == AudioTestState::Running && now_ms_ >= audio_test_end_ms_) {
        audio_test_state_ = AudioTestState::Done;
        audio_test_level_ = 412;  // 模拟回环测得电平（约 41%）
        audio_test_output_ = true;
    }
    process_events(now_ms_);
    for (auto& kv : accounts_) process_account(kv.second);
}

bool MockSipEngine::send_dtmf(const std::string& call_id, const std::string& digits) {
    const CallInfo* c = find_call(call_id);
    if (!c || c->state != CallState::Connected) return false;
    if (!is_valid_dtmf_digits(digits)) return false;
    dtmf_log_.emplace_back(call_id, normalize_dtmf_digits(digits));
    return true;
}

std::vector<SipAudioDevice> MockSipEngine::audio_devices() const {
    return {
        SipAudioDevice{"default", "系统默认设备", true, true, true},
        SipAudioDevice{"0", "内置麦克风（模拟）", true, false, false},
        SipAudioDevice{"1", "内置扬声器（模拟）", false, true, false},
        SipAudioDevice{"2", "USB 耳机（模拟）", true, true, false},
    };
}

bool MockSipEngine::apply_audio_devices(const std::string& input_id, const std::string& output_id,
                                        std::string* error) {
    const auto devs = audio_devices();
    auto valid = [&devs](const std::string& id, bool want_input) {
        if (id.empty() || id == "default") return true;
        for (const auto& d : devs) {
            if (d.id == id && (want_input ? d.has_input : d.has_output)) return true;
        }
        return false;
    };
    if (!valid(input_id, true)) {
        if (error) *error = "输入设备不存在或不支持采集";
        return false;
    }
    if (!valid(output_id, false)) {
        if (error) *error = "输出设备不存在或不支持播放";
        return false;
    }
    audio_input_ = input_id.empty() ? "default" : input_id;
    audio_output_ = output_id.empty() ? "default" : output_id;
    return true;
}

bool MockSipEngine::start_audio_test(int duration_ms) {
    if (audio_test_state_ == AudioTestState::Running) return false;
    if (duration_ms <= 0) duration_ms = 3000;
    audio_test_state_ = AudioTestState::Running;
    audio_test_end_ms_ = now_ms_ + duration_ms;
    audio_test_level_ = -1;
    audio_test_output_ = true;
    audio_test_error_.clear();
    return true;
}

SipAudioTestResult MockSipEngine::audio_test_result() const {
    SipAudioTestResult r;
    r.state = audio_test_state_;
    r.input_level_permille = audio_test_level_;
    r.output_played = audio_test_output_;
    r.error = audio_test_error_;
    return r;
}

void MockSipEngine::schedule(int64_t due_ms, ScheduledEvent::Kind kind,
                             const std::string& call_id, const std::string& target, int code) {
    ScheduledEvent ev;
    ev.due_ms = due_ms;
    ev.kind = kind;
    ev.call_id = call_id;
    ev.target = target;
    ev.code = code;
    events_[call_id].push_back(ev);
}

void MockSipEngine::process_events(int64_t now_ms) {
    for (auto& kv : events_) {
        auto& list = kv.second;
        std::vector<ScheduledEvent> due;
        std::vector<ScheduledEvent> rest;
        for (const auto& ev : list) {
            if (ev.due_ms <= now_ms) {
                due.push_back(ev);
            } else {
                rest.push_back(ev);
            }
        }
        list = rest;
        std::stable_sort(due.begin(), due.end(),
                         [](const ScheduledEvent& a, const ScheduledEvent& b) {
                             return a.due_ms < b.due_ms;
                         });
        for (const auto& ev : due) {
            CallInfo* c = find_call(ev.call_id);
            switch (ev.kind) {
                case ScheduledEvent::Kind::DialRinging:
                    if (c && c->state == CallState::Dialing) {
                        c->state = CallState::Ringing;
                        emit_state(*c);
                    }
                    break;
                case ScheduledEvent::Kind::DialConnected:
                    if (c && (c->state == CallState::Dialing || c->state == CallState::Ringing)) {
                        c->state = CallState::Connected;
                        c->connected_at_ms = now_ms;
                        c->sip_final_status = 200;
                        emit_state(*c);
                    }
                    break;
                case ScheduledEvent::Kind::AnswerConnect:
                    if (c && c->state == CallState::Incoming) {
                        c->state = CallState::Connected;
                        c->connected_at_ms = now_ms;
                        c->sip_final_status = 200;
                        emit_state(*c);
                    }
                    break;
                case ScheduledEvent::Kind::TransferAccepted:
                    if (c && c->state == CallState::Transferring) {
                        if (listener_) {
                            listener_->on_transfer_progress(c->call_id, TransferOutcome::InProgress,
                                                            202, ev.target);
                        }
                        schedule(now_ms + config_.transfer_notify_ms,
                                 ScheduledEvent::Kind::TransferResult, ev.call_id, ev.target);
                    }
                    break;
                case ScheduledEvent::Kind::TransferResult:
                    if (c && c->state == CallState::Transferring) {
                        if (config_.transfer_fail) {
                            c->state = CallState::Connected;
                            c->remote_held = false;
                            emit_state(*c);
                            if (listener_) {
                                listener_->on_transfer_progress(c->call_id, TransferOutcome::Failed,
                                                                config_.transfer_fail_code,
                                                                ev.target);
                            }
                        } else {
                            if (listener_) {
                                listener_->on_transfer_progress(c->call_id,
                                                                TransferOutcome::Succeeded, 200,
                                                                ev.target);
                            }
                            c->state = CallState::Ended;
                            c->ended_at_ms = now_ms;
                            c->end_reason = "transferred";
                            emit_state(*c);
                        }
                    }
                    break;
                case ScheduledEvent::Kind::ConsultRinging: {
                    auto it = consults_.find(ev.call_id);
                    if (it != consults_.end() && it->second.active) {
                        it->second.state = CallState::Ringing;
                        if (listener_) {
                            listener_->on_consult_state_changed(ev.call_id, CallState::Ringing, 180);
                        }
                        if (config_.consult_auto_answer) {
                            schedule(now_ms + config_.consult_answer_ms,
                                     ScheduledEvent::Kind::ConsultConnected, ev.call_id);
                        }
                    }
                    break;
                }
                case ScheduledEvent::Kind::ConsultConnected: {
                    auto it = consults_.find(ev.call_id);
                    if (it != consults_.end() && it->second.active) {
                        it->second.state = CallState::Connected;
                        it->second.connected_at_ms = now_ms;
                        if (listener_) {
                            listener_->on_consult_state_changed(ev.call_id, CallState::Connected,
                                                                200);
                        }
                    }
                    break;
                }
            }
        }
    }
}

CallInfo* MockSipEngine::find_call(const std::string& call_id) {
    for (auto& kv : calls_) {
        for (auto& c : kv.second) {
            if (c.call_id == call_id) return &c;
        }
    }
    return nullptr;
}

const CallInfo* MockSipEngine::find_call(const std::string& call_id) const {
    for (const auto& kv : calls_) {
        for (const auto& c : kv.second) {
            if (c.call_id == call_id) return &c;
        }
    }
    return nullptr;
}

void MockSipEngine::emit_state(CallInfo& call) {
    if (listener_) listener_->on_call_state_changed(call);
}

TestResult MockSipEngine::test_connection(const std::string& account_id) {
    TestResult out;
    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) {
        out.error_code = "SIP_ACCOUNT_NOT_FOUND";
        out.message = "连接测试失败：线路不存在";
        return out;
    }
    const RouteInfo route = resolve_route(it->second.acc);
    out.rtt_ms = config_.register_latency_ms * (config_.reg_require_auth ? 2 : 1);
    if (!route.error.empty()) {
        out.ok = false;
        out.error_code = route.error;
        out.message = "连接测试失败：DNS SRV 查询无记录（SIP_DNS_SRV_FAILED）";
        return out;
    }
    if (config_.reg_fail_code != 0) {
        out.ok = false;
        out.sip_code = config_.reg_fail_code;
        out.error_code = "SIP_REG_FAILED";
        out.message = "连接测试失败：SIP " + std::to_string(config_.reg_fail_code) + " · 往返 " +
                      std::to_string(out.rtt_ms) + "ms";
        return out;
    }
    out.ok = true;
    out.sip_code = 200;
    out.message = "连接测试通过：REGISTER 200 OK · 往返 " + std::to_string(out.rtt_ms) + "ms";
    return out;
}

bool MockSipEngine::is_registered(const std::string& account_id) const {
    auto it = accounts_.find(account_id);
    return it != accounts_.end() && it->second.machine.runtime().state == RegState::Registered;
}

bool MockSipEngine::has_registered_account() const {
    for (const auto& kv : accounts_) {
        if (kv.second.machine.runtime().state == RegState::Registered) return true;
    }
    return false;
}

RegRuntime MockSipEngine::registration(const std::string& account_id) const {
    auto it = accounts_.find(account_id);
    return it == accounts_.end() ? RegRuntime{} : it->second.machine.runtime();
}

const Account* MockSipEngine::account(const std::string& account_id) const {
    auto it = accounts_.find(account_id);
    return it == accounts_.end() ? nullptr : &it->second.acc;
}

std::string MockSipEngine::dial(const std::string& account_id, const std::string& raw_number,
                                std::string* error) {
    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) {
        if (error) *error = "请选择外呼线路";
        return "";
    }
    const Account& acc = it->second.acc;
    if (!acc.enabled) {
        if (error) *error = "线路未启用，无法呼叫";
        return "";
    }
    if (it->second.machine.runtime().state != RegState::Registered) {
        if (error) *error = "线路未注册，无法呼叫";
        return "";
    }
    if (!is_valid_dial_number(raw_number)) {
        if (error) *error = "请输入号码";
        return "";
    }
    const RouteInfo route = resolve_route(acc);
    if (!route.error.empty()) {
        if (error) *error = "线路地址解析失败（" + route.error + "）";
        return "";
    }
    const std::string target = build_outbound_target(acc, raw_number);
    CallInfo c;
    c.call_id = new_call_id();
    c.sip_call_id = uuid_v4() + "@calldesk";
    c.account_id = account_id;
    c.direction = "out";
    c.peer_number = target;
    c.to_number = target;
    c.state = CallState::Dialing;
    c.created_at_ms = now_ms_;
    calls_[c.call_id].push_back(c);
    last_dial_route_ = route;
    if (config_.auto_progress_calls) {
        schedule(now_ms_ + config_.dial_ring_ms, ScheduledEvent::Kind::DialRinging, c.call_id);
        schedule(now_ms_ + config_.dial_ring_ms + config_.dial_connect_ms,
                 ScheduledEvent::Kind::DialConnected, c.call_id);
    }
    emit_state(*find_call(c.call_id));
    return c.call_id;
}

std::string MockSipEngine::incoming_call(const std::string& account_id, const std::string& from,
                                         const std::string& to) {
    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) return "";
    if (!it->second.acc.enabled) return "";
    if (it->second.machine.runtime().state != RegState::Registered) return "";
    if (active_call_count() >= 1) return "";  // 首版单活动通话（Q13）
    CallInfo c;
    c.call_id = new_call_id();
    c.sip_call_id = uuid_v4() + "@calldesk";
    c.account_id = account_id;
    c.direction = "in";
    c.peer_number = from;
    c.to_number = to;
    c.state = CallState::Incoming;
    c.created_at_ms = now_ms_;
    calls_[c.call_id].push_back(c);
    const CallInfo& stored = calls_[c.call_id].back();
    if (listener_) listener_->on_incoming_call(stored);
    return c.call_id;
}

bool MockSipEngine::answer(const std::string& call_id) {
    CallInfo* c = find_call(call_id);
    if (!c || c->state != CallState::Incoming) return false;
    if (config_.async_answer) {
        // 模拟真实 PJSIP：answer 只回 200 OK，Connected 由异步回调（下一 tick）触发
        schedule(now_ms_ + config_.answer_connect_ms, ScheduledEvent::Kind::AnswerConnect, call_id);
        return true;
    }
    c->state = CallState::Connected;
    c->connected_at_ms = now_ms_;
    c->sip_final_status = 200;
    emit_state(*c);
    return true;
}

bool MockSipEngine::reject(const std::string& call_id) {
    CallInfo* c = find_call(call_id);
    if (!c || c->state != CallState::Incoming) return false;
    c->state = CallState::Ended;
    c->ended_at_ms = now_ms_;
    c->sip_final_status = 603;
    emit_state(*c);
    return true;
}

bool MockSipEngine::hangup(const std::string& call_id) {
    CallInfo* c = find_call(call_id);
    if (!c || c->state == CallState::Ended) return false;
    if (c->end_reason.empty()) c->end_reason = "caller_hangup";
    c->state = CallState::Ended;
    c->ended_at_ms = now_ms_;
    auto cit = consults_.find(call_id);
    if (cit != consults_.end() && cit->second.active) {
        cit->second.active = false;
        cit->second.state = CallState::Idle;
        if (listener_) listener_->on_consult_state_changed(call_id, CallState::Idle, 0);
    }
    emit_state(*c);
    return true;
}

bool MockSipEngine::simulate_remote_hangup(const std::string& call_id) {
    CallInfo* c = find_call(call_id);
    if (!c || !is_active_state(c->state)) return false;
    c->state = CallState::Ended;
    c->ended_at_ms = now_ms_;
    c->end_reason = "caller_hangup";
    emit_state(*c);
    return true;
}

bool MockSipEngine::simulate_call_failure(const std::string& call_id, int sip_code) {
    CallInfo* c = find_call(call_id);
    if (!c || (c->state != CallState::Dialing && c->state != CallState::Ringing &&
               c->state != CallState::Incoming)) {
        return false;
    }
    c->state = CallState::Ended;
    c->ended_at_ms = now_ms_;
    c->sip_final_status = sip_code;
    emit_state(*c);
    return true;
}

bool MockSipEngine::set_hold(const std::string& call_id, bool hold) {
    CallInfo* c = find_call(call_id);
    if (!c) return false;
    if (hold && c->state == CallState::Connected) {
        c->state = CallState::Held;
        c->remote_held = true;
        emit_state(*c);
        return true;
    }
    if (!hold && c->state == CallState::Held) {
        c->state = CallState::Connected;
        c->remote_held = false;
        emit_state(*c);
        return true;
    }
    return false;
}

bool MockSipEngine::set_mute(const std::string& call_id, bool mute) {
    CallInfo* c = find_call(call_id);
    if (!c) return false;
    c->muted = mute;
    return true;
}

bool MockSipEngine::push_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
    const CallInfo* c = find_call(call_id);
    if (!c || !pcm || samples == 0) return false;
    if (c->state != CallState::Connected) return false;
    injected_audio_.insert(injected_audio_.end(), pcm, pcm + samples);
    ++injected_audio_calls_;
    return true;
}

void MockSipEngine::flush_remote_audio(const std::string& call_id) {
    if (!find_call(call_id)) return;
    injected_audio_.clear();
    ++flush_remote_count_;
}

void MockSipEngine::set_uplink_suppressed(const std::string& call_id, bool suppressed) {
    if (!find_call(call_id)) return;
    uplink_suppressed_ = suppressed;
}

bool MockSipEngine::simulate_capture_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
    const CallInfo* c = find_call(call_id);
    if (!c || c->state != CallState::Connected) return false;
    if (audio_listener_) audio_listener_->on_sip_capture_audio(call_id, pcm, samples);
    return true;
}

bool MockSipEngine::simulate_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
    const CallInfo* c = find_call(call_id);
    if (!c || c->state != CallState::Connected) return false;
    if (audio_listener_) audio_listener_->on_sip_remote_audio(call_id, pcm, samples);
    return true;
}

bool MockSipEngine::blind_transfer(const std::string& call_id, const std::string& target) {
    CallInfo* c = find_call(call_id);
    if (!c) return false;
    if (c->state != CallState::Connected && c->state != CallState::Held) return false;
    if (target.empty()) return false;
    c->state = CallState::Transferring;
    c->transfer_target = target;
    emit_state(*c);
    schedule(now_ms_ + config_.transfer_accepted_ms, ScheduledEvent::Kind::TransferAccepted,
             call_id, target);
    return true;
}

bool MockSipEngine::start_attended_transfer(const std::string& call_id,
                                            const std::string& target, std::string* error) {
    CallInfo* c = find_call(call_id);
    if (!c || c->state != CallState::Connected) {
        if (error) *error = "当前通话状态无法发起咨询转";
        return false;
    }
    if (target.empty()) {
        if (error) *error = "请输入转接目标";
        return false;
    }
    consults_[call_id] = ConsultLeg{true, target, CallState::Dialing, 0};
    if (c->state == CallState::Connected) {
        c->state = CallState::Held;
        c->remote_held = true;
        emit_state(*c);
    }
    if (listener_) listener_->on_consult_state_changed(call_id, CallState::Dialing, 0);
    schedule(now_ms_ + config_.dial_ring_ms, ScheduledEvent::Kind::ConsultRinging, call_id);
    return true;
}

bool MockSipEngine::complete_attended_transfer(const std::string& call_id) {
    auto it = consults_.find(call_id);
    CallInfo* c = find_call(call_id);
    if (!c || it == consults_.end() || !it->second.active) return false;
    if (it->second.state != CallState::Connected) return false;
    const std::string target = it->second.target;
    it->second.active = false;
    it->second.state = CallState::Idle;
    if (listener_) listener_->on_consult_state_changed(call_id, CallState::Idle, 0);
    c->state = CallState::Transferring;
    c->transfer_target = target;
    emit_state(*c);
    schedule(now_ms_ + config_.transfer_accepted_ms, ScheduledEvent::Kind::TransferAccepted,
             call_id, target);
    return true;
}

bool MockSipEngine::cancel_attended_transfer(const std::string& call_id) {
    auto it = consults_.find(call_id);
    CallInfo* c = find_call(call_id);
    if (!c || it == consults_.end() || !it->second.active) return false;
    it->second.active = false;
    it->second.state = CallState::Idle;
    if (listener_) listener_->on_consult_state_changed(call_id, CallState::Idle, 0);
    if (c->state == CallState::Held) {
        c->state = CallState::Connected;
        c->remote_held = false;
        emit_state(*c);
    }
    return true;
}

const CallInfo* MockSipEngine::call(const std::string& call_id) const {
    return find_call(call_id);
}

std::vector<CallInfo> MockSipEngine::calls() const {
    std::vector<CallInfo> out;
    for (const auto& kv : calls_) {
        for (const auto& c : kv.second) out.push_back(c);
    }
    return out;
}

int MockSipEngine::active_call_count() const {
    int n = 0;
    for (const auto& kv : calls_) {
        for (const auto& c : kv.second) {
            if (is_active_state(c.state)) ++n;
        }
    }
    return n;
}

RouteInfo MockSipEngine::route_for_test(const std::string& account_id) const {
    auto it = accounts_.find(account_id);
    return it == accounts_.end() ? RouteInfo{} : it->second.route;
}

const std::string& MockSipEngine::last_password_for_test(const std::string& account_id) const {
    static const std::string kEmpty;
    auto it = accounts_.find(account_id);
    return it == accounts_.end() ? kEmpty : it->second.password;
}

}  // namespace calldesk::sip
