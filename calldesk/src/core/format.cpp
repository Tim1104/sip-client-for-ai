// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/format.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace calldesk {
namespace {

bool all_digits(const std::string& s) {
    if (s.empty()) return false;
    return std::all_of(s.begin(), s.end(),
                       [](unsigned char c) { return std::isdigit(c) != 0; });
}

}  // namespace

std::string sanitize_dial_input(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if ((c >= '0' && c <= '9') || c == '*' || c == '#' || c == '+') {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string format_dial_display(const std::string& raw) {
    const std::string clean = sanitize_dial_input(raw);
    if (clean.size() == 11 && clean[0] == '1' && all_digits(clean)) {
        return clean.substr(0, 3) + " " + clean.substr(3, 4) + " " + clean.substr(7, 4);
    }
    return clean;
}

bool is_valid_dial_number(const std::string& raw) {
    const std::string clean = sanitize_dial_input(raw);
    if (clean.empty()) return false;
    // 必须至少包含一个数字；纯 * / # / + 视为非法
    return std::any_of(clean.begin(), clean.end(),
                       [](unsigned char c) { return std::isdigit(c) != 0; });
}

bool is_extension_number(const std::string& s, int min_len, int max_len) {
    if (!all_digits(s)) return false;
    return static_cast<int>(s.size()) >= min_len && static_cast<int>(s.size()) <= max_len;
}

std::string apply_outbound_prefix(const std::string& number, const std::string& prefix) {
    if (prefix.empty()) return number;
    const std::string clean = sanitize_dial_input(number);
    if (is_extension_number(clean)) return clean;
    if (!clean.empty() && clean[0] == '+') return clean;  // 国际号码自带 +，不加前缀
    if (clean.rfind(prefix, 0) == 0) return clean;        // 已带前缀不重复加
    return prefix + clean;
}

bool is_internal_call(const std::string& peer_number, const std::string& account_type) {
    if (account_type == "intercom") return true;
    return is_extension_number(sanitize_dial_input(peer_number), 3, 6);
}

CallerIdent parse_caller_ident(const std::string& raw_user) {
    CallerIdent out;
    std::string s;
    for (unsigned char c : raw_user) {
        if (!std::isspace(c)) s.push_back(static_cast<char>(c));
    }
    out.number = s;
    if (s.size() > 32 || s.empty()) {
        out.kind = CallerKind::Unknown;
        return out;
    }
    bool digits_only = true;
    size_t start = (!s.empty() && s[0] == '+') ? 1 : 0;
    if (start >= s.size()) digits_only = false;
    for (size_t i = start; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) digits_only = false;
    }
    if (!digits_only) {
        out.kind = CallerKind::Unknown;
        return out;
    }
    if (start == 0 && s.size() <= 6) {
        out.kind = CallerKind::Extension;
        if (s.size() >= 3) out.room_number = s;
    } else {
        out.kind = CallerKind::External;
    }
    return out;
}

std::string mask_phone(const std::string& number) {
    if (number.size() < 7) {
        if (number.size() <= 2) return number;
        return number.substr(0, 1) + std::string(number.size() - 2, '*') +
               number.substr(number.size() - 1);
    }
    std::string out = number.substr(0, 3);
    out.append(number.size() - 7, '*');
    out += number.substr(number.size() - 4);
    return out;
}

std::string mask_sensitive_text(const std::string& text) {
    // 识别连续数字串：18 位按身份证掩码（首 4 尾 4），16–19 位按银行卡掩码（首 4 尾 4）
    std::string out;
    size_t i = 0;
    while (i < text.size()) {
        if (std::isdigit(static_cast<unsigned char>(text[i]))) {
            size_t j = i;
            while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
            const size_t len = j - i;
            // 避免把更长数字串截断误判：仅处理两侧不是数字的独立串
            if (len == 18) {
                out += text.substr(i, 4);
                out.append(10, '*');
                out += text.substr(j - 4, 4);
            } else if (len >= 16 && len <= 19) {
                out += text.substr(i, 4);
                out.append(len - 8, '*');
                out += text.substr(j - 4, 4);
            } else {
                out += text.substr(i, len);
            }
            i = j;
        } else {
            out.push_back(text[i]);
            ++i;
        }
    }
    return out;
}

std::string format_duration(int seconds) {
    if (seconds < 0) seconds = 0;
    char buf[32];
    if (seconds >= 3600) {
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", seconds / 3600, (seconds / 60) % 60,
                      seconds % 60);
    } else {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", seconds / 60, seconds % 60);
    }
    return buf;
}

}  // namespace calldesk
