// SPDX-License-Identifier: GPL-3.0-or-later
// 账号字段校验、SIP URI 解析、DNS SRV 目标选择（RFC 3263）与出站代理/前缀路由（PRD 6.8 / 7.1）
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/rules/config_rules.h"
#include "sip/sip_types.h"

namespace calldesk::sip {

struct SipUri {
    bool valid = false;
    std::string scheme = "sip";
    std::string host;
    int port = 0;  // 0 = 未指定（使用默认端口）
    std::string transport;  // udp/tcp/tls 或空
    std::string user;
    std::string error;
};

// 解析 sip:/sips:/stun:/turn: 形式 URI（不接受空格与用户信息 except 可选 user@）
SipUri parse_uri(const std::string& uri);

// 账号整体校验（必填项/URI/端口/数值范围）；返回第一条错误
rules::Validation validate_account(const Account& acc);

// DNS SRV 查询名推导（PRD 6.8）：
//   留空 → 由域名按 transport 自动拼 _sip._udp/_sip._tcp/_sips._tcp
//   裸域 → 自动推导；已带 _svc._proto. 前缀 → 原样
std::string srv_query_name(const std::string& srv_domain, const std::string& domain,
                           Transport transport);

struct SrvRecord {
    int priority = 0;
    int weight = 0;
    int port = 0;
    std::string target;
};

// RFC 3263：按 priority 升序；同优先级内按 weight 加权选择（rand 返回 [0, weight_total)）
// 返回排序后的尝试顺序（priority 升序，同优先级按加权结果顺序），空输入返回空
std::vector<SrvRecord> order_srv_records(const std::vector<SrvRecord>& records,
                                         const std::function<double()>& rand01);

// 最终信令目标地址
struct SignalTarget {
    std::string host;
    int port = 5060;
    std::string transport;  // udp/tcp/tls
    bool via_proxy = false;
    std::string error;      // 非空表示解析失败（如 SIP_DNS_SRV_FAILED）
};
// 直接解析 #accServer（SRV 关闭时）；未写端口时 UDP/TCP=5060、TLS=5061
SignalTarget resolve_server_target(const Account& acc);
// 解析 #accObOn 的出站代理目标；未写端口时按 transport 默认端口
SignalTarget resolve_outbound_target(const Account& acc);

// 外呼路由：号码加前缀（3–6 位分机不加，Q18），并返回目标 URI user
std::string build_outbound_target(const Account& acc, const std::string& number);

// DTMF 拨号串校验：非空、≤32 位、仅含 0-9 * # A-D（a-d 视为大写）
bool is_valid_dtmf_digits(const std::string& digits);
// 规范化为大写（调用前须已通过校验）
std::string normalize_dtmf_digits(const std::string& digits);

}  // namespace calldesk::sip
