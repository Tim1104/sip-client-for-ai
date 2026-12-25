// SPDX-License-Identifier: GPL-3.0-or-later
#include "sip/account_rules.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "core/format.h"
#include "core/rules/config_rules.h"

namespace calldesk::sip {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool all_digits(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isdigit(c)) return false;
    }
    return true;
}

bool valid_port(int port) { return port >= 1 && port <= 65535; }

int default_port_for(const std::string& transport, const std::string& scheme) {
    if (transport == "tls" || scheme == "sips") return 5061;
    return 5060;
}

}  // namespace

SipUri parse_uri(const std::string& raw) {
    SipUri out;
    const std::string s = rules::trim(raw);
    if (s.empty()) {
        out.error = "URI 不能为空";
        return out;
    }
    const auto scheme_pos = s.find("://");
    const auto colon = s.find(':');
    if (colon == std::string::npos) {
        out.error = "URI 缺少 scheme";
        return out;
    }
    out.scheme = lower(s.substr(0, colon));
    if (out.scheme != "sip" && out.scheme != "sips" && out.scheme != "stun" &&
        out.scheme != "turn") {
        out.error = "不支持的 URI scheme";
        return out;
    }
    size_t pos = colon + 1;
    // sip:user@host 形式（user 部分对服务器 URI 不常用，但允许）
    std::string rest;
    if (scheme_pos != std::string::npos && pos == scheme_pos) {
        pos += 2;
    }
    rest = s.substr(pos);
    // 参数部分（;transport=tcp）
    std::string params;
    const auto semi = rest.find(';');
    if (semi != std::string::npos) {
        params = rest.substr(semi + 1);
        rest = rest.substr(0, semi);
    }
    // 去掉可能的路径
    const auto slash = rest.find('/');
    if (slash != std::string::npos) rest = rest.substr(0, slash);
    const auto at = rest.rfind('@');
    if (at != std::string::npos) {
        out.user = rest.substr(0, at);
        rest = rest.substr(at + 1);
    }
    if (rest.empty()) {
        out.error = "URI 缺少主机";
        return out;
    }
    // IPv6 字面量 [::1]:5060
    if (rest[0] == '[') {
        const auto close = rest.find(']');
        if (close == std::string::npos) {
            out.error = "IPv6 地址格式错误";
            return out;
        }
        out.host = rest.substr(0, close + 1);
        if (close + 1 < rest.size()) {
            if (rest[close + 1] != ':') {
                out.error = "URI 端口格式错误";
                return out;
            }
            const std::string port_s = rest.substr(close + 2);
            if (!all_digits(port_s)) {
                out.error = "URI 端口格式错误";
                return out;
            }
            out.port = std::atoi(port_s.c_str());
            if (!valid_port(out.port)) {
                out.error = "端口超出范围（1–65535）";
                return out;
            }
        }
    } else {
        const auto port_colon = rest.rfind(':');
        if (port_colon != std::string::npos) {
            out.host = rest.substr(0, port_colon);
            const std::string port_s = rest.substr(port_colon + 1);
            if (!all_digits(port_s) || std::atoi(port_s.c_str()) <= 0 ||
                std::atoi(port_s.c_str()) > 65535) {
                out.error = "端口超出范围（1–65535）";
                return out;
            }
            out.port = std::atoi(port_s.c_str());
        } else {
            out.host = rest;
        }
    }
    if (out.host.empty()) {
        out.error = "URI 缺少主机";
        return out;
    }
    // 解析参数
    size_t p = 0;
    while (p < params.size()) {
        const auto next = params.find(';', p);
        const std::string kv = params.substr(p, next == std::string::npos ? std::string::npos
                                                                           : next - p);
        const auto eq = kv.find('=');
        if (eq != std::string::npos) {
            const std::string key = lower(rules::trim(kv.substr(0, eq)));
            const std::string value = lower(rules::trim(kv.substr(eq + 1)));
            if (key == "transport") {
                if (value != "udp" && value != "tcp" && value != "tls") {
                    out.error = "transport 仅支持 udp / tcp / tls";
                    return out;
                }
                out.transport = value;
            }
        }
        if (next == std::string::npos) break;
        p = next + 1;
    }
    out.valid = true;
    return out;
}

rules::Validation validate_account(const Account& acc) {
    using rules::Validation;
    auto fail = [](const std::string& msg) { return Validation{false, msg}; };
    if (rules::trim(acc.name).empty()) return fail("请填写线路名称");
    if (acc.type != "pbx" && acc.type != "trunk" && acc.type != "intercom") {
        return fail("线路类型不合法");
    }
    if (rules::trim(acc.username).empty()) return fail("请填写用户名/分机号");
    const std::string domain = rules::trim(acc.domain);
    if (domain.empty()) return fail("请填写域名/Realm");
    for (unsigned char c : domain) {
        if (std::isspace(c)) return fail("域名不能包含空白");
    }
    if (acc.transport == Transport::Tls && acc.srtp == SrtpMode::Mandatory) {
        // TLS 时 SRTP 可选：强制加密也合法；仅作说明，不报错
    }
    if (acc.reg_expires < 60 || acc.reg_expires > 3600) return fail("注册有效期需在 60–3600 秒之间");
    if (acc.keepalive < 10 || acc.keepalive > 300) return fail("心跳间隔需在 10–300 秒之间");
    if (acc.max_concurrency != 1 && acc.max_concurrency != 2 && acc.max_concurrency != 4) {
        return fail("最大并发仅支持 1 / 2 / 4 路");
    }
    if (!acc.prefix.empty() && !all_digits(acc.prefix)) return fail("外呼前缀需为数字");
    if (rules::trim(acc.server).empty()) return fail("请填写 SIP 服务器/Proxy");
    const SipUri server = parse_uri(acc.server);
    if (!server.valid) return fail("SIP 服务器地址格式不正确：" + server.error);
    if (server.scheme != "sip" && server.scheme != "sips") {
        return fail("SIP 服务器地址需以 sip: 或 sips: 开头");
    }
    if (!acc.stun.empty()) {
        const SipUri stun = parse_uri(acc.stun);
        if (!stun.valid) return fail("STUN/TURN 地址格式不正确：" + stun.error);
        if (stun.scheme != "stun" && stun.scheme != "turn") {
            return fail("STUN/TURN 地址需以 stun: 或 turn: 开头");
        }
    }
    if (acc.srv_on && !acc.srv_domain.empty()) {
        const std::string d = rules::trim(acc.srv_domain);
        for (unsigned char c : d) {
            if (std::isspace(c)) return fail("SRV 查询域名格式不正确");
        }
    }
    if (acc.ob_on) {
        if (rules::trim(acc.ob_proxy).empty()) return fail("启用出站代理时请填写代理地址");
        const SipUri proxy = parse_uri(acc.ob_proxy);
        if (!proxy.valid) return fail("出站代理地址格式不正确：" + proxy.error);
        if (proxy.scheme != "sip" && proxy.scheme != "sips") {
            return fail("出站代理地址需以 sip: 或 sips: 开头");
        }
        if (acc.ob_auth == ProxyAuth::Separate && rules::trim(acc.ob_username).empty()) {
            return fail("请填写代理账号");
        }
    }
    return Validation{true, ""};
}

std::string srv_query_name(const std::string& srv_domain, const std::string& domain,
                           Transport transport) {
    const std::string explicit_name = rules::trim(srv_domain);
    auto has_service = [](const std::string& d) {
        return d.rfind("_sip._udp.", 0) == 0 || d.rfind("_sip._tcp.", 0) == 0 ||
               d.rfind("_sips._tcp.", 0) == 0 || d.rfind("_sip._tls.", 0) == 0;
    };
    if (!explicit_name.empty()) {
        if (has_service(explicit_name)) return explicit_name;
        const char* svc = "_sip._udp.";
        if (transport == Transport::Tcp) svc = "_sip._tcp.";
        if (transport == Transport::Tls) svc = "_sips._tcp.";
        return std::string(svc) + explicit_name;
    }
    const std::string d = rules::trim(domain);
    if (d.empty()) return "";
    if (has_service(d)) return d;
    const char* svc = "_sip._udp.";
    if (transport == Transport::Tcp) svc = "_sip._tcp.";
    if (transport == Transport::Tls) svc = "_sips._tcp.";
    return std::string(svc) + d;
}

std::vector<SrvRecord> order_srv_records(const std::vector<SrvRecord>& records,
                                         const std::function<double()>& rand01) {
    if (records.empty()) return {};
    std::vector<SrvRecord> sorted = records;
    std::stable_sort(sorted.begin(), sorted.end(), [](const SrvRecord& a, const SrvRecord& b) {
        return a.priority < b.priority;
    });
    std::vector<SrvRecord> out;
    size_t i = 0;
    while (i < sorted.size()) {
        size_t j = i;
        while (j < sorted.size() && sorted[j].priority == sorted[i].priority) ++j;
        // 同优先级内按 RFC 2782 加权随机排序
        std::vector<SrvRecord> group(sorted.begin() + static_cast<long>(i),
                                     sorted.begin() + static_cast<long>(j));
        std::vector<SrvRecord> order;
        while (!group.empty()) {
            int total = 0;
            for (const auto& r : group) total += std::max(0, r.weight);
            double pick = total > 0 ? rand01() * total : 0.0;
            size_t chosen = 0;
            if (total > 0) {
                int acc = 0;
                for (size_t k = 0; k < group.size(); ++k) {
                    acc += std::max(0, group[k].weight);
                    if (pick < acc) {
                        chosen = k;
                        break;
                    }
                    chosen = k;
                }
            }
            order.push_back(group[chosen]);
            group.erase(group.begin() + static_cast<long>(chosen));
        }
        for (const auto& r : order) out.push_back(r);
        i = j;
    }
    return out;
}

SignalTarget resolve_server_target(const Account& acc) {
    SignalTarget target;
    const SipUri uri = parse_uri(acc.server);
    if (!uri.valid) {
        target.error = "SIP server invalid";
        return target;
    }
    target.host = uri.host;
    target.transport = !uri.transport.empty() ? uri.transport : to_string(acc.transport);
    target.port = uri.port > 0 ? uri.port
                               : default_port_for(target.transport, uri.scheme);
    return target;
}

SignalTarget resolve_outbound_target(const Account& acc) {
    SignalTarget target;
    const SipUri uri = parse_uri(acc.ob_proxy);
    if (!uri.valid) {
        target.error = "outbound proxy invalid";
        return target;
    }
    target.host = uri.host;
    target.transport = !uri.transport.empty() ? uri.transport : to_string(acc.transport);
    target.port = uri.port > 0 ? uri.port : default_port_for(target.transport, uri.scheme);
    target.via_proxy = true;
    return target;
}

std::string build_outbound_target(const Account& acc, const std::string& number) {
    return apply_outbound_prefix(number, acc.prefix);
}

bool is_valid_dtmf_digits(const std::string& digits) {
    if (digits.empty() || digits.size() > 32) return false;
    for (char c : digits) {
        const bool digit = c >= '0' && c <= '9';
        const bool sym = c == '*' || c == '#';
        const bool abc = (c >= 'A' && c <= 'D') || (c >= 'a' && c <= 'd');
        if (!digit && !sym && !abc) return false;
    }
    return true;
}

std::string normalize_dtmf_digits(const std::string& digits) {
    std::string out = digits;
    for (char& c : out) {
        if (c >= 'a' && c <= 'd') c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

}  // namespace calldesk::sip
