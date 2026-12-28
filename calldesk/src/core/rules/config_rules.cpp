// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/rules/config_rules.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace calldesk::rules {
namespace {

constexpr const char* kAiEndpointError =
    "AI 接入地址需以 wss:// 开头（本机调试可用 ws://127.0.0.1）";
constexpr const char* kAgentIdError =
    "Agent ID 需为标准 UUID，例如 4dd560c2-dacb-4f62-9009-545ea2e63984";
constexpr const char* kTelemetryUrlError =
    "遥测网关地址需为 https:// 开头（本机调试可用 http://127.0.0.1），且不能带 query 或 fragment";
constexpr const char* kFallbackPhoneError =
    "兜底号码不能为空，且只能包含数字、字母及 + * # . - ( ) @ : 等字符";
constexpr const char* kTriggersError = "至少保留一个触发转人工的条件";

bool has_space(const std::string& s) {
    return std::any_of(s.begin(), s.end(),
                       [](unsigned char c) { return std::isspace(c) != 0; });
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// 取 "scheme://" 之后、第一个 '/' 之前的 authority；无 ':' 时返回 host。
// host 为空返回 false。
bool split_host(const std::string& rest, std::string& host) {
    const std::string authority = rest.substr(0, rest.find('/'));
    if (authority.empty()) return false;
    if (authority[0] == '[') {  // IPv6 字面量
        const auto close = authority.find(']');
        if (close == std::string::npos) return false;
        host = authority.substr(0, close + 1);
        return true;
    }
    const auto colon = authority.find(':');
    host = authority.substr(0, colon);
    return !host.empty();
}

bool is_local_host(const std::string& host) {
    const std::string h = lower(host);
    return h == "localhost" || h == "127.0.0.1" || h == "[::1]";
}

bool is_hex(char c) {
    return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

}  // namespace

std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool is_uuid(const std::string& s) {
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!is_hex(c)) {
            return false;
        }
    }
    return true;
}

std::string normalize_uuid(const std::string& s) { return lower(trim(s)); }

bool is_local_ws_endpoint(const std::string& url) {
    const std::string u = trim(url);
    if (!starts_with(u, "ws://")) return false;
    if (has_space(u)) return false;
    std::string host;
    if (!split_host(u.substr(5), host)) return false;
    return is_local_host(host);
}

Validation validate_ai_endpoint(const std::string& url) {
    const std::string u = trim(url);
    if (u.empty()) return {false, "请填写 AI 接入地址"};
    if (has_space(u)) return {false, kAiEndpointError};

    if (starts_with(u, "wss://")) {
        std::string host;
        if (!split_host(u.substr(6), host) || host.find('@') != std::string::npos ||
            host[0] == ':') {
            return {false, kAiEndpointError};
        }
        return {true, {}};
    }
    if (is_local_ws_endpoint(u)) return {true, {}};
    return {false, kAiEndpointError};
}

Validation validate_agent_id(const std::string& agent_id) {
    const std::string id = trim(agent_id);
    if (id.empty()) return {false, "请填写 Agent ID"};
    if (!is_uuid(id)) return {false, kAgentIdError};
    return {true, {}};
}

Validation validate_api_key(const std::string& api_key) {
    if (trim(api_key).empty()) return {false, "请填写 API Key"};
    return {true, {}};
}

Validation validate_ai_connection(const std::string& endpoint,
                                  const std::string& agent_id,
                                  const std::string& api_key) {
    if (const auto r = validate_ai_endpoint(endpoint); !r.ok) return r;
    if (const auto r = validate_agent_id(agent_id); !r.ok) return r;
    return validate_api_key(api_key);
}

Validation validate_telemetry_url(const std::string& url) {
    const std::string u = trim(url);
    if (u.empty() || has_space(u)) return {false, kTelemetryUrlError};
    if (u.find('?') != std::string::npos || u.find('#') != std::string::npos) {
        return {false, kTelemetryUrlError};
    }
    if (u.find('@') != std::string::npos) return {false, kTelemetryUrlError};

    std::string scheme;
    std::string rest;
    if (starts_with(u, "https://")) {
        scheme = "https";
        rest = u.substr(8);
    } else if (starts_with(u, "http://")) {
        scheme = "http";
        rest = u.substr(7);
    } else {
        return {false, kTelemetryUrlError};
    }

    std::string host;
    if (!split_host(rest, host)) return {false, kTelemetryUrlError};
    if (host[0] == ':') return {false, kTelemetryUrlError};

    if (scheme == "http" && !is_local_host(host)) return {false, kTelemetryUrlError};
    return {true, {}};
}

Validation validate_fallback_phone(const std::string& raw) {
    // 兜底号码不做严格格式校验：可能是手机号、香港/国际区号号码，也可能是内部 SIP 号码
    // （如 sip:8005@192.168.1.117、8005@域、带 * / # 的分机等）。只做「非空 + 基本字符白名单」。
    std::string s;
    s.reserve(raw.size());
    for (const char c : raw) {
        if (std::isspace(static_cast<unsigned char>(c))) continue;
        s.push_back(c);
    }
    if (s.empty()) return {false, kFallbackPhoneError};
    for (const char c : s) {
        if (std::isdigit(static_cast<unsigned char>(c))) continue;
        if (std::isalpha(static_cast<unsigned char>(c))) continue;  // sip/sips scheme、域名
        if (c == '+' || c == '*' || c == '#' || c == '.' || c == '-' ||
            c == '(' || c == ')' || c == '@' || c == ':') {
            continue;
        }
        return {false, kFallbackPhoneError};
    }
    return {true, {}};
}

Validation validate_handover_triggers(const std::vector<std::string>& triggers) {
    std::size_t valid = 0;
    for (const auto& t : triggers) {
        if (t == "ask" || t == "low" || t == "timeout" || t == "barge") ++valid;
    }
    if (valid == 0) return {false, kTriggersError};
    return {true, {}};
}

int clamp_max_concurrency(int value) { return std::clamp(value, 1, 50); }

}  // namespace calldesk::rules
