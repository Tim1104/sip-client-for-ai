// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/rules/transfer_rules.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "core/rules/config_rules.h"

namespace calldesk::rules {
namespace {

bool all_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return std::isdigit(c) != 0;
    });
}

long to_number(const std::string& s) { return std::strtol(s.c_str(), nullptr, 10); }

bool entry_matches(const std::string& entry, long ext_num, const std::string& ext) {
    const std::string e = trim(entry);
    if (e.empty()) return false;
    const auto dash = e.find('-');
    if (dash == std::string::npos) return e == ext;
    const std::string lo = trim(e.substr(0, dash));
    const std::string hi = trim(e.substr(dash + 1));
    if (!all_digits(lo) || !all_digits(hi)) return false;
    const long a = to_number(lo);
    const long b = to_number(hi);
    return a <= ext_num && ext_num <= b;
}

bool list_matches(const std::string& list, long ext_num, const std::string& ext) {
    std::size_t start = 0;
    while (start <= list.size()) {
        const auto comma = list.find(',', start);
        const std::string item = list.substr(start, comma == std::string::npos
                                                        ? std::string::npos
                                                        : comma - start);
        if (entry_matches(item, ext_num, ext)) return true;
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return false;
}

bool list_is_empty(const std::vector<std::string>& v) {
    return std::all_of(v.begin(), v.end(),
                       [](const std::string& s) { return trim(s).empty(); });
}

bool contains(const std::vector<std::string>& v, long n, const std::string& ext) {
    return std::any_of(v.begin(), v.end(), [&](const std::string& s) {
        return list_matches(s, n, ext);
    });
}

std::string format_target(const ContactTarget& t) { return t.ext + " " + t.name; }

}  // namespace

std::vector<ContactTarget> build_handover_candidates(
    const std::vector<ContactTarget>& agents,
    const std::string& queue_ext,
    const std::string& queue_name) {
    std::vector<ContactTarget> agents_on;
    for (const auto& a : agents) {
        if (a.ai_handover && !a.ext.empty() && a.ext != queue_ext) agents_on.push_back(a);
    }
    std::sort(agents_on.begin(), agents_on.end(),
              [](const ContactTarget& a, const ContactTarget& b) { return a.ext < b.ext; });

    std::vector<ContactTarget> out;
    out.push_back({queue_ext, queue_name, true});
    out.insert(out.end(), agents_on.begin(), agents_on.end());
    return out;
}

Resolution resolve_contact(const std::string& raw,
                          const std::vector<ContactTarget>& candidates) {
    const std::string contact = trim(raw);
    if (contact.empty()) {
        return {Resolution::Status::Error, {}, "Missing required argument: contact", {}};
    }

    const auto is_candidate = [](const ContactTarget& t) {
        return t.ai_handover && !t.ext.empty();
    };

    // 2) 纯数字且 3–6 位 → 分机精确匹配
    if (all_digits(contact) && contact.size() >= 3 && contact.size() <= 6) {
        for (const auto& c : candidates) {
            if (is_candidate(c) && c.ext == contact) {
                return {Resolution::Status::Ok, c.ext, {}, {}};
            }
        }
        return {Resolution::Status::Error, {},
                "Contact not available for AI transfer: " + contact, {}};
    }

    // 3a) 姓名精确匹配
    std::vector<ContactTarget> hits;
    for (const auto& c : candidates) {
        if (is_candidate(c) && c.name == contact) hits.push_back(c);
    }
    if (hits.size() == 1) return {Resolution::Status::Ok, hits[0].ext, {}, {}};
    if (hits.size() > 1) {
        std::vector<std::string> names;
        names.reserve(hits.size());
        for (const auto& h : hits) names.push_back(format_target(h));
        return {Resolution::Status::Error, {}, "Ambiguous contact: " + contact, names};
    }

    // 3b) 姓名前缀 / 包含匹配（唯一才通过）
    hits.clear();
    for (const auto& c : candidates) {
        if (!is_candidate(c)) continue;
        const bool prefix = c.name.rfind(contact, 0) == 0;
        const bool within = c.name.find(contact) != std::string::npos;
        if (prefix || within) hits.push_back(c);
    }
    if (hits.size() == 1) return {Resolution::Status::Ok, hits[0].ext, {}, {}};
    if (hits.size() > 1) {
        std::vector<std::string> names;
        names.reserve(hits.size());
        for (const auto& h : hits) names.push_back(format_target(h));
        return {Resolution::Status::Error, {}, "Ambiguous contact: " + contact, names};
    }

    // 4) 未命中：不区分"不存在 / 非同事 / 未开启"，统一文案
    return {Resolution::Status::Error, {},
            "Contact not available for AI transfer: " + contact, {}};
}

Resolution validate_extension(const std::string& raw, const ExtPolicy& policy) {
    const std::string ext = trim(raw);
    if (ext.empty()) {
        return {Resolution::Status::Error, {}, "Missing required argument: extension", {}};
    }
    if (!all_digits(ext)) {
        return {Resolution::Status::Error, {}, "Extension must contain digits only", {}};
    }
    const int min_len = std::max(1, policy.min_len);
    const int max_len = std::max(min_len, policy.max_len);
    if (static_cast<int>(ext.size()) < min_len || static_cast<int>(ext.size()) > max_len) {
        return {Resolution::Status::Error, {},
                "Extension length must be between " + std::to_string(min_len) + " and " +
                    std::to_string(max_len),
                {}};
    }

    const long n = to_number(ext);
    if (!list_is_empty(policy.blocked) && contains(policy.blocked, n, ext)) {
        return {Resolution::Status::Error, {},
                "Extension " + ext + " is blocked by policy", {}};
    }
    if (!list_is_empty(policy.allowed) && !contains(policy.allowed, n, ext)) {
        return {Resolution::Status::Error, {},
                "Extension " + ext + " is not allowed by policy", {}};
    }
    return {Resolution::Status::Ok, ext, {}, {}};
}

}  // namespace calldesk::rules
