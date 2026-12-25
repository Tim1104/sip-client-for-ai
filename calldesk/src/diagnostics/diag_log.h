// SPDX-License-Identifier: GPL-3.0-or-later
// 调试日志（PRD 7.7.1）：分级/模块过滤、按日文件与大小滚动、保留期清理、脱敏、
// 异常窗口日志自动保留（incidents/inc-YYYYMMDD-HHMMSS）、实时显示缓冲。
#pragma once

#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "storage/settings.h"

namespace calldesk::diagnostics {

enum class LogLevel { Error = 0, Warn = 1, Info = 2, Debug = 3, Trace = 4 };

const char* level_name(LogLevel lv);
bool parse_level(const std::string& name, LogLevel* out);
bool is_valid_module(const std::string& module);

struct DiagConfig {
    bool sip_on = false;
    bool debug_on = false;
    std::string level = "debug";  // error|warn|info|debug|trace
    std::string nic = "auto";
    int size_mb = 50;
    std::string dir;
    int keep_days = 7;
    std::set<std::string> modules = {"sip", "udp", "rtp", "ai", "asr"};
    bool redact = true;
    bool incident_keep = true;

    static DiagConfig load(SettingsStore& settings);
    static std::set<std::string> default_modules();
};

struct DiagEntry {
    int64_t ts_ms = 0;
    LogLevel level = LogLevel::Info;
    std::string module;
    std::string message;  // 已脱敏的正文（含 key=value）
};

// 脱敏：Bearer/Authorization、X-SIP-Caller、response=/nonce=/password=/secret=/pass/授权码 → ****；
// 11 位手机号中间四位掩码；原始长度提示保留为 <redacted:N> 形式（可选）。
std::string redact_log_text(const std::string& text, bool redact);

class DiagLog {
public:
    DiagLog() = default;
    ~DiagLog();

    // 打开（创建目录）；dir 为空时仅内存模式（测试/演示）
    bool open(const DiagConfig& cfg, std::string* error = nullptr);
    void close();
    void set_config(const DiagConfig& cfg);
    const DiagConfig& config() const { return cfg_; }

    // 写入一条日志；返回是否被接受（模块/级别过滤后）
    bool log(LogLevel lv, const std::string& module, const std::string& message, int64_t now_ms);
    bool error(const std::string& module, const std::string& msg, int64_t now);
    bool warn(const std::string& module, const std::string& msg, int64_t now);
    bool info(const std::string& module, const std::string& msg, int64_t now);
    bool debug(const std::string& module, const std::string& msg, int64_t now);
    bool trace(const std::string& module, const std::string& msg, int64_t now);

    std::string format_entry(const DiagEntry& e) const;

    // 异常自动保留：把 [now-30s, now+2min] 窗口内日志写入 incidents/inc-YYYYMMDD-HHMMSS/{log.txt,meta.json}
    bool capture_incident(const std::string& type, int64_t now_ms, const std::string& call_id);
    std::string last_incident_dir() const { return last_incident_dir_; }

    // 清理普通日志（超保留期）；异常保留目录不受影响。返回删除文件数
    int cleanup_old_logs(int64_t now_ms);
    // 实时控制台缓冲
    std::vector<DiagEntry> recent_entries(size_t limit = 200) const;
    void clear_console_buffer();
    std::string current_log_path() const { return current_path_; }

private:
    DiagConfig cfg_;
    std::string current_path_;
    std::string current_date_;  // YYYYMMDD
    std::ofstream out_;
    std::string last_incident_dir_;
    int64_t current_size_ = 0;
    std::deque<DiagEntry> recent_;
    std::string day_for(int64_t ms) const;
    std::string log_path_for(const std::string& day) const;
    bool open_day_file(const std::string& day, std::string* error);
    void rotate_if_needed(size_t incoming_bytes, int64_t now_ms);
};

}  // namespace calldesk::diagnostics
