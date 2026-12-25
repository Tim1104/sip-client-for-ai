// SPDX-License-Identifier: GPL-3.0-or-later
// 号码、拨号、脱敏、时长格式化与主叫分类规则（PRD 6.1 / 7.3.12 / 6.6 / Q18 / Q27）
#pragma once

#include <string>

namespace calldesk {

// 拨号输入消毒：仅保留 0-9 * # +（PRD 6.1）
std::string sanitize_dial_input(const std::string& raw);
// 展示格式化：纯数字 11 位且以 1 开头 → 3-4-4（"138 0013 5621"），其他原样（仅消毒）
std::string format_dial_display(const std::string& raw);
// 合法号码：非空、仅合法字符、至少一个数字
bool is_valid_dial_number(const std::string& raw);

// 外呼目标：3–6 位纯数字分机不加前缀，其余加（Q18）
std::string apply_outbound_prefix(const std::string& number, const std::string& prefix);

// 内线呼叫判定（Q27）：对端为纯 3–6 位数字（命中分机号段）或线路类型为 intercom
bool is_internal_call(const std::string& peer_number, const std::string& account_type);

enum class CallerKind { Extension, External, Unknown };
struct CallerIdent {
    CallerKind kind = CallerKind::Unknown;
    std::string number;       // trim 后原始号码
    std::string room_number;  // 仅 extension 且长度 >= 3 时非空（7.3.12）
};
// 从 From URI user 解析（7.3.12）：只接受 ^\+?[0-9]+$
CallerIdent parse_caller_ident(const std::string& raw_user);

// 号码脱敏 138****5621（保留首 3 尾 4，中间四位；不足 7 位时保留首尾各 1 位）
std::string mask_phone(const std::string& number);
// 转写文本脱敏：18 位身份证（3101**********1234）与 16–19 位银行卡
std::string mask_sensitive_text(const std::string& text);

// 秒 → mm:ss（或 hh:mm:ss，超过 1 小时）
std::string format_duration(int seconds);

// 是否为 3–6 位纯数字分机
bool is_extension_number(const std::string& s, int min_len = 3, int max_len = 6);

}  // namespace calldesk
