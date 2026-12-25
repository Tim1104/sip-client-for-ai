// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics/diag_log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "core/json.h"
#include "core/time_util.h"

namespace calldesk::diagnostics {

namespace {

std::string lower_copy(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool starts_with_ci(const std::string& s, size_t pos, const std::string& needle) {
    if (pos + needle.size() > s.size()) return false;
    for (size_t i = 0; i < needle.size(); ++i) {
        const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(s[pos + i])));
        const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(needle[i])));
        if (a != b) return false;
    }
    return true;
}

bool is_value_end(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' || c == ';' || c == '&';
}

void mask_sensitive_keys(std::string& text) {
    static const char* kKeys[] = {"authorization", "x-sip-caller", "response", "nonce",
                                  "password",      "passwd",       "secret",   "token",
                                  "api_key",       "apikey",       "pass",     "授权码"};
    for (const char* key : kKeys) {
        size_t from = 0;
        while (from < text.size()) {
            const size_t pos = lower_copy(text).find(key, from);
            if (pos == std::string::npos) break;
            // 左侧边界：非字母数字，避免误伤 "compass" 等
            if (pos > 0 && std::isalnum(static_cast<unsigned char>(text[pos - 1]))) {
                from = pos + 1;
                continue;
            }
            size_t i = pos + std::string(key).size();
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
            if (i >= text.size() || (text[i] != '=' && text[i] != ':')) {
                from = pos + 1;
                continue;
            }
            ++i;  // 跳过 = 或 :
            while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
            const size_t vs = i;
            if (starts_with_ci(text, vs, "Bearer ")) {
                i = vs + 7;
            }
            while (i < text.size() && !is_value_end(text[i])) ++i;
            const size_t ve = i;
            if (ve > vs) {
                text.replace(vs, ve - vs, "****");
                from = vs + 4;
            } else {
                from = ve;
            }
        }
    }
    // 独立 Bearer 令牌
    size_t from = 0;
    while (from < text.size()) {
        const size_t pos = lower_copy(text).find("bearer ", from);
        if (pos == std::string::npos) break;
        size_t i = pos + 7;
        const size_t vs = i;
        while (i < text.size() && !is_value_end(text[i])) ++i;
        if (i > vs) {
            text.replace(pos, i - pos, "****");
            from = pos + 4;
        } else {
            from = pos + 7;
        }
    }
}

void mask_phone_numbers(std::string& text) {
    // 11 位、以 1 开头的连续数字 → 保留首 3 尾 4，中间四位 ****
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] >= '0' && text[i] <= '9') {
            size_t j = i;
            while (j < text.size() && text[j] >= '0' && text[j] <= '9') ++j;
            const size_t len = j - i;
            const bool left_ok = i == 0 || !(text[i - 1] >= '0' && text[i - 1] <= '9');
            if (len == 11 && text[i] == '1' && left_ok) {
                text.replace(i + 3, 4, "****");
                i += 12;  // 3 + 4 + 4 后移一位（长度 +1）
            } else {
                i = j;
            }
        } else {
            ++i;
        }
    }
}

}  // namespace

const char* level_name(LogLevel lv) {
    switch (lv) {
        case LogLevel::Error: return "ERROR";
        case LogLevel::Warn: return "WARN";
        case LogLevel::Info: return "INFO";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Trace: return "TRACE";
    }
    return "INFO";
}

bool parse_level(const std::string& name, LogLevel* out) {
    const std::string n = lower_copy(name);
    if (n == "error") { if (out) *out = LogLevel::Error; return true; }
    if (n == "warn" || n == "warning") { if (out) *out = LogLevel::Warn; return true; }
    if (n == "info") { if (out) *out = LogLevel::Info; return true; }
    if (n == "debug") { if (out) *out = LogLevel::Debug; return true; }
    if (n == "trace") { if (out) *out = LogLevel::Trace; return true; }
    return false;
}

bool is_valid_module(const std::string& module) {
    static const char* kModules[] = {"app", "sip", "udp", "rtp", "ai", "asr", "ui"};
    for (const char* m : kModules) {
        if (module == m) return true;
    }
    return false;
}

std::set<std::string> DiagConfig::default_modules() {
    return {"sip", "udp", "rtp", "ai", "asr"};
}

DiagConfig DiagConfig::load(SettingsStore& settings) {
    DiagConfig c;
    // PRD 7.8.3 键名（sip_capture / debug_log / max_file_mb / auto_keep_incident）优先；
    // 兼容早期以 sip_on / debug_on / size_mb / incident_keep 写入的旧配置。
    const Json legacy_sip = settings.get("diag.sip_on");
    c.sip_on = legacy_sip.is_null() ? settings.get_bool("diag.sip_capture", false) : legacy_sip.as_bool();
    const Json legacy_dbg = settings.get("diag.debug_on");
    c.debug_on = legacy_dbg.is_null() ? settings.get_bool("diag.debug_log", false) : legacy_dbg.as_bool();
    c.level = settings.get_string("diag.level", "debug");
    LogLevel lv;
    if (!parse_level(c.level, &lv)) c.level = "debug";
    c.nic = settings.get_string("diag.nic", "auto");
    const Json legacy_size = settings.get("diag.size_mb");
    c.size_mb = static_cast<int>(legacy_size.is_null() ? settings.get_int("diag.max_file_mb", 50)
                                                       : legacy_size.as_int(50));
    if (c.size_mb < 1) c.size_mb = 1;
    c.dir = settings.get_string("diag.dir", "logs");
    c.keep_days = static_cast<int>(settings.get_int("diag.keep_days", 7));
    if (c.keep_days < 1) c.keep_days = 1;
    c.redact = settings.get_bool("diag.redact", true);
    const Json legacy_inc = settings.get("diag.incident_keep");
    c.incident_keep = legacy_inc.is_null() ? settings.get_bool("diag.auto_keep_incident", true)
                                           : legacy_inc.as_bool();
    const Json mods = settings.get("diag.modules");
    auto apply_modules = [&c](const Json& arr) {
        if (!arr.is_array()) return;
        std::set<std::string> set;
        for (const Json& item : arr.items()) {
            if (item.is_string() && is_valid_module(item.as_string())) set.insert(item.as_string());
        }
        c.modules = set;
    };
    if (mods.is_array()) {
        apply_modules(mods);
    } else if (mods.is_string() && !mods.as_string().empty()) {
        Json parsed;
        if (Json::parse(mods.as_string(), parsed)) apply_modules(parsed);
    }
    return c;
}

std::string redact_log_text(const std::string& text, bool redact) {
    if (!redact) return text;
    std::string out = text;
    mask_sensitive_keys(out);
    mask_phone_numbers(out);
    return out;
}

DiagLog::~DiagLog() { close(); }

bool DiagLog::open(const DiagConfig& cfg, std::string* error) {
    close();
    cfg_ = cfg;
    recent_.clear();
    current_size_ = 0;
    if (cfg_.dir.empty()) return true;
    std::error_code ec;
    std::filesystem::create_directories(cfg_.dir, ec);
    if (ec) {
        if (error) *error = "diag-dir-failed";
        return false;
    }
    return true;
}

void DiagLog::close() {
    if (out_.is_open()) out_.close();
    out_.clear();
}

void DiagLog::set_config(const DiagConfig& cfg) { cfg_ = cfg; }

std::string DiagLog::day_for(int64_t ms) const { return date_compact(ms, true); }

std::string DiagLog::log_path_for(const std::string& day) const {
    return (std::filesystem::path(cfg_.dir) / ("calldesk-" + day + ".log")).string();
}

bool DiagLog::open_day_file(const std::string& day, std::string* error) {
    if (out_.is_open()) out_.close();
    current_path_ = log_path_for(day);
    current_date_ = day;
    out_.open(current_path_, std::ios::out | std::ios::app | std::ios::binary);
    if (!out_.is_open()) {
        if (error) *error = "diag-file-open-failed";
        return false;
    }
    std::error_code ec;
    const auto sz = std::filesystem::file_size(current_path_, ec);
    current_size_ = ec ? 0 : static_cast<int64_t>(sz);
    return true;
}

void DiagLog::rotate_if_needed(size_t incoming_bytes, int64_t now_ms) {
    if (cfg_.dir.empty() || !out_.is_open()) return;
    const int64_t limit = static_cast<int64_t>(std::max(1, cfg_.size_mb)) * 1024 * 1024;
    if (current_size_ == 0 || current_size_ + static_cast<int64_t>(incoming_bytes) <= limit) return;
    out_.close();
    const std::string base = (std::filesystem::path(cfg_.dir) /
                              ("calldesk-" + current_date_)).string();
    std::error_code ec;
    for (int n = 1; n < 1000; ++n) {
        const std::string target = base + "." + std::to_string(n) + ".log";
        if (!std::filesystem::exists(target, ec)) {
            std::filesystem::rename(current_path_, target, ec);
            break;
        }
    }
    out_.open(current_path_, std::ios::out | std::ios::trunc | std::ios::binary);
    current_size_ = 0;
    (void)now_ms;
}

std::string DiagLog::format_entry(const DiagEntry& e) const {
    const CivilTime t = civil_from_ms_local(e.ts_ms);
    int ms = static_cast<int>(e.ts_ms % 1000);
    if (ms < 0) ms += 1000;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d", t.year, t.month, t.day,
                  t.hour, t.minute, t.second, ms);
    return std::string(buf) + " [" + level_name(e.level) + "] [" + e.module + "] " + e.message;
}

bool DiagLog::log(LogLevel lv, const std::string& module, const std::string& message,
                  int64_t now_ms) {
    if (cfg_.modules.find(module) == cfg_.modules.end()) return false;
    LogLevel configured = LogLevel::Debug;
    if (!parse_level(cfg_.level, &configured)) configured = LogLevel::Debug;
    if (static_cast<int>(lv) > static_cast<int>(configured)) return false;
    DiagEntry e;
    e.ts_ms = now_ms;
    e.level = lv;
    e.module = module;
    e.message = redact_log_text(message, cfg_.redact);
    const std::string line = format_entry(e) + "\n";
    if (!cfg_.dir.empty()) {
        const std::string day = day_for(now_ms);
        if (!out_.is_open() || day != current_date_) {
            open_day_file(day, nullptr);
        }
        rotate_if_needed(line.size(), now_ms);
        if (out_.is_open()) {
            out_.write(line.data(), static_cast<std::streamsize>(line.size()));
            out_.flush();
            current_size_ += static_cast<int64_t>(line.size());
        }
    }
    recent_.push_back(std::move(e));
    while (recent_.size() > 2000) recent_.pop_front();
    return true;
}

bool DiagLog::error(const std::string& m, const std::string& msg, int64_t now) {
    return log(LogLevel::Error, m, msg, now);
}
bool DiagLog::warn(const std::string& m, const std::string& msg, int64_t now) {
    return log(LogLevel::Warn, m, msg, now);
}
bool DiagLog::info(const std::string& m, const std::string& msg, int64_t now) {
    return log(LogLevel::Info, m, msg, now);
}
bool DiagLog::debug(const std::string& m, const std::string& msg, int64_t now) {
    return log(LogLevel::Debug, m, msg, now);
}
bool DiagLog::trace(const std::string& m, const std::string& msg, int64_t now) {
    return log(LogLevel::Trace, m, msg, now);
}

bool DiagLog::capture_incident(const std::string& type, int64_t now_ms,
                               const std::string& call_id) {
    if (cfg_.dir.empty()) return false;
    const CivilTime t = civil_from_ms_local(now_ms);
    char name[48];
    std::snprintf(name, sizeof(name), "inc-%04d%02d%02d-%02d%02d%02d", t.year, t.month, t.day,
                  t.hour, t.minute, t.second);
    const auto dir = std::filesystem::path(cfg_.dir) / "incidents" / name;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return false;
    std::ofstream f((dir / "log.txt").string(), std::ios::binary | std::ios::trunc);
    if (!f) return false;
    for (const auto& e : recent_) {
        if (e.ts_ms >= now_ms - 30000 && e.ts_ms <= now_ms + 120000) {
            f << format_entry(e) << "\n";
        }
    }
    f.close();
    Json meta = Json::object();
    meta["type"] = Json(type);
    meta["time"] = Json(iso8601_utc(now_ms));
    meta["call_id"] = Json(call_id.empty() ? Json() : Json(call_id));
    std::ofstream mf((dir / "meta.json").string(), std::ios::binary | std::ios::trunc);
    if (mf) mf << meta.dump(2);
    last_incident_dir_ = dir.string();
    return true;
}

int DiagLog::cleanup_old_logs(int64_t now_ms) {
    if (cfg_.dir.empty()) return 0;
    const std::string cutoff_day = date_compact(now_ms - static_cast<int64_t>(cfg_.keep_days) * 86400000LL, true);
    int removed = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(cfg_.dir, ec)) {
        if (ec || !entry.is_regular_file()) continue;
        const std::string name = entry.path().filename().string();
        if (name.rfind("calldesk-", 0) != 0 || name.size() < 18) continue;
        const std::string day = name.substr(9, 8);
        bool digits = day.size() == 8;
        for (char c : day) {
            if (c < '0' || c > '9') digits = false;
        }
        if (!digits) continue;
        if (name.substr(9).find(".log") == std::string::npos) continue;
        if (day < cutoff_day) {
            std::error_code ec2;
            if (std::filesystem::remove(entry.path(), ec2)) ++removed;
        }
    }
    return removed;
}

std::vector<DiagEntry> DiagLog::recent_entries(size_t limit) const {
    std::vector<DiagEntry> out;
    const size_t start = recent_.size() > limit ? recent_.size() - limit : 0;
    for (size_t i = start; i < recent_.size(); ++i) out.push_back(recent_[i]);
    return out;
}

void DiagLog::clear_console_buffer() { recent_.clear(); }

}  // namespace calldesk::diagnostics
