// SPDX-License-Identifier: GPL-3.0-or-later
// 注册状态机（PRD 6.8 状态与边界 / 7.1）：未启用 → 注册中 → 已注册 → 失败/过期 → 重试
// 规则：401/407 摘要鉴权重试一次；423 按 Min-Expires 调整；失败退避 5s→60s；注销 Expires: 0
#pragma once

#include <cstdint>
#include <string>

#include "sip/sip_types.h"

namespace calldesk::sip {

struct RegistrationAction {
    enum class Kind { None, SendRegister, SendUnregister };
    Kind kind = Kind::None;
    bool with_auth = false;
    int expires = 300;
    int delay_ms = 0;  // 相对调用时刻的延迟（0 = 立即）
};

class RegistrationMachine {
public:
    RegistrationMachine(std::string account_id = "", int reg_expires = 300, int keepalive_sec = 30);

    void enable(int64_t now_ms);
    void disable(int64_t now_ms);  // 需要时产出 SendUnregister
    void reset_runtime();         // 配置变更后回到未启用（不产生注销）

    // 调用一次并取走当前应立即执行的动作
    RegistrationAction poll(int64_t now_ms);

    // REGISTER 事务结果
    // code: SIP 状态码；0 表示超时/网络失败；min_expires 仅 423 时有意义
    void on_register_response(int64_t now_ms, int code, int rtt_ms, int min_expires = 0);
    // 已注册状态下的保活失败/网络断开
    void on_transport_lost(int64_t now_ms);

    const RegRuntime& runtime() const { return runtime_; }
    bool enabled() const { return enabled_; }
    int failures() const { return failures_; }
    int64_t next_action_at_ms() const { return next_action_at_ms_; }
    int64_t re_register_at_ms() const { return re_register_at_ms_; }
    const std::string& account_id() const { return account_id_; }

private:
    void schedule(int64_t now_ms, int64_t delay_ms);
    int backoff_ms() const;

    std::string account_id_;
    bool enabled_ = false;
    int reg_expires_ = 300;
    int keepalive_sec_ = 30;
    int failures_ = 0;
    bool auth_retried_ = false;
    bool pending_register_ = false;
    int64_t next_action_at_ms_ = -1;
    int64_t re_register_at_ms_ = -1;
    RegRuntime runtime_;
};

}  // namespace calldesk::sip
