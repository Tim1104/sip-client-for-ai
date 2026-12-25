// SPDX-License-Identifier: GPL-3.0-or-later
#include "sip/registration.h"

#include <algorithm>

namespace calldesk::sip {

RegistrationMachine::RegistrationMachine(std::string account_id, int reg_expires,
                                         int keepalive_sec)
    : account_id_(std::move(account_id)), reg_expires_(reg_expires), keepalive_sec_(keepalive_sec) {
    runtime_.state = RegState::Disabled;
    runtime_.expires = reg_expires;
}

void RegistrationMachine::reset_runtime() {
    enabled_ = false;
    failures_ = 0;
    auth_retried_ = false;
    pending_register_ = false;
    next_action_at_ms_ = -1;
    re_register_at_ms_ = -1;
    runtime_ = RegRuntime{};
    runtime_.expires = reg_expires_;
}

void RegistrationMachine::enable(int64_t now_ms) {
    enabled_ = true;
    failures_ = 0;
    auth_retried_ = false;
    pending_register_ = true;
    runtime_.state = RegState::Registering;
    runtime_.code = 0;
    runtime_.reason.clear();
    runtime_.last_error.clear();
    schedule(now_ms, 0);
}

void RegistrationMachine::disable(int64_t now_ms) {
    (void)now_ms;
    enabled_ = false;
    pending_register_ = false;
    next_action_at_ms_ = -1;
    re_register_at_ms_ = -1;
    runtime_.state = RegState::Disabled;
    runtime_.code = 0;
    runtime_.registered_at_ms = 0;
}

void RegistrationMachine::schedule(int64_t now_ms, int64_t delay_ms) {
    next_action_at_ms_ = now_ms + delay_ms;
}

int RegistrationMachine::backoff_ms() const {
    int f = std::max(1, failures_);
    int delay = 5000;
    for (int i = 1; i < f && delay < 60000; ++i) delay *= 2;
    return std::min(delay, 60000);
}

RegistrationAction RegistrationMachine::poll(int64_t now_ms) {
    RegistrationAction action;
    if (!enabled_) return action;
    if (next_action_at_ms_ < 0 && re_register_at_ms_ >= 0 && now_ms >= re_register_at_ms_) {
        re_register_at_ms_ = -1;
        pending_register_ = true;
        next_action_at_ms_ = now_ms;
    }
    if (next_action_at_ms_ < 0 || now_ms < next_action_at_ms_) return action;
    if (pending_register_) {
        pending_register_ = false;
        next_action_at_ms_ = -1;
        runtime_.state = RegState::Registering;
        action.kind = RegistrationAction::Kind::SendRegister;
        action.with_auth = auth_retried_;
        action.expires = runtime_.expires;
        return action;
    }
    return action;
}

void RegistrationMachine::on_register_response(int64_t now_ms, int code, int rtt_ms,
                                               int min_expires) {
    if (!enabled_) return;
    runtime_.last_rtt_ms = rtt_ms;
    if (code == 401 || code == 407) {
        if (!auth_retried_) {
            auth_retried_ = true;
            pending_register_ = true;
            runtime_.state = RegState::Registering;
            schedule(now_ms, 0);
            return;
        }
        // 鉴权重试后仍 401/407 → 按失败处理
    }
    if (code == 200) {
        failures_ = 0;
        auth_retried_ = false;
        pending_register_ = false;
        runtime_.state = RegState::Registered;
        runtime_.code = 200;
        runtime_.reason = "OK";
        runtime_.last_error.clear();
        runtime_.registered_at_ms = now_ms;
        // 在到期前 keepalive 秒重新注册
        int lead = std::min(std::max(keepalive_sec_, 5), std::max(5, runtime_.expires / 2));
        int refresh_in = std::max(5, runtime_.expires - lead);
        re_register_at_ms_ = now_ms + static_cast<int64_t>(refresh_in) * 1000;
        next_action_at_ms_ = -1;
        return;
    }
    if (code == 423 && min_expires > 0) {
        // Min-Expires 调整后立即重试（不增加失败计数）
        runtime_.expires = std::clamp(min_expires, 60, 3600);
        pending_register_ = true;
        auth_retried_ = false;
        schedule(now_ms, 0);
        return;
    }
    // 其他失败 / 超时（code == 0）
    ++failures_;
    runtime_.state = RegState::Failed;
    runtime_.code = code;
    runtime_.reason = code == 0 ? "timeout" : ("SIP " + std::to_string(code));
    runtime_.last_error = code == 0 ? "SIP_REG_TIMEOUT" : "SIP_REG_FAILED";
    pending_register_ = true;
    // 一旦被 401/407 质询过，后续 REGISTER 事务都携带摘要鉴权
    schedule(now_ms, backoff_ms());
}

void RegistrationMachine::on_transport_lost(int64_t now_ms) {
    if (!enabled_) return;
    if (runtime_.state == RegState::Registered) {
        runtime_.state = RegState::Expired;
        runtime_.last_error = "transport_lost";
        pending_register_ = true;
        schedule(now_ms, 0);
    }
}

}  // namespace calldesk::sip
