// SPDX-License-Identifier: GPL-3.0-or-later
// PRD: 6.9.2（AI 接入校验）、6.10.6（遥测地址）、6.9.2（兜底号码 / 触发条件 / 并发上限）、7.4.1（relay 地址）
#pragma once

#include <string>
#include <vector>

namespace calldesk::rules {

struct Validation {
    bool ok = true;
    std::string message;  // 失败时为可直接用于 Toast 的中文文案（与原型一致）
};

// ---- 通用 ----
std::string trim(const std::string& s);
bool is_uuid(const std::string& s);          // 8-4-4-4-12 hex，大小写均可
std::string normalize_uuid(const std::string& s);  // trim + 小写

// ---- AI 接入（6.9.2「适配器连接」卡） ----
// 顺序：地址 → Agent ID → API Key（返回第一条错误）
Validation validate_ai_connection(const std::string& endpoint,
                                  const std::string& agent_id,
                                  const std::string& api_key);

bool is_local_ws_endpoint(const std::string& url);  // ws://localhost | 127.0.0.1 | [::1]
Validation validate_ai_endpoint(const std::string& url);
Validation validate_agent_id(const std::string& agent_id);
Validation validate_api_key(const std::string& api_key);

// ---- 遥测 Relay 基础地址（6.10.6 / 7.4.1） ----
// https://host[/path]；仅 localhost / 127.0.0.1 / [::1] 允许 http://；
// 不得含 userinfo、query、fragment、空白。
Validation validate_telemetry_url(const std::string& url);

// ---- 转人工策略 ----
// 兜底号码：宽松校验（手机号/香港或国际区号/内部 SIP 号码均可），
// 去空白后非空，且仅含数字、字母及 + * # . - ( ) @ : 等字符。
Validation validate_fallback_phone(const std::string& raw);

// 触发条件：取值 ask | low | timeout | barge，至少保留 1 个
Validation validate_handover_triggers(const std::vector<std::string>& triggers);

// 并发会话上限：1–50（默认 20）
int clamp_max_concurrency(int value);

}  // namespace calldesk::rules
