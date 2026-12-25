// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics/diag_bundle.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

#include "core/time_util.h"
#include "diagnostics/zip_writer.h"

namespace calldesk::diagnostics {
namespace {

namespace fs = std::filesystem;

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string mask_text_line(const std::string& text) {
    // 日志行在写入 DiagLog 前已由调用方脱敏；此处仅防御性遮蔽 Bearer 令牌形态
    std::string out = text;
    const std::string key = "Bearer ";
    size_t pos = 0;
    while ((pos = out.find(key, pos)) != std::string::npos) {
        size_t end = pos + key.size();
        while (end < out.size() && out[end] != ' ' && out[end] != '\r' && out[end] != '\n') {
            out[end] = '*';
            ++end;
        }
        pos = end;
    }
    return out;
}

bool is_sensitive_key(const std::string& key) {
    const std::string k = lower_ascii(key);
    // 钥匙串引用（keychain://...）只是引用名，不含凭证
    if (k.size() > 4 && k.compare(k.size() - 4, 4, "_ref") == 0) return false;
    static const char* kWords[] = {"pass",     "password", "token",     "secret",       "api_key",
                                   "apikey",   "auth",     "credential", "private_key", "cookie"};
    for (const char* w : kWords) {
        if (k.find(w) != std::string::npos) return true;
    }
    return false;
}

uint32_t rd32(const std::string& b, size_t off) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<uint32_t>(static_cast<unsigned char>(b[off + i])) << (8 * i);
    }
    return v;
}

bool read_file_capped(const std::string& path, size_t max_bytes, std::string* out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    f.seekg(0, std::ios::beg);
    if (size < 0) return false;
    size_t to_read = static_cast<size_t>(size);
    if (to_read > max_bytes) to_read = max_bytes;
    out->resize(to_read);
    if (to_read > 0) f.read(&(*out)[0], static_cast<std::streamsize>(to_read));
    out->resize(static_cast<size_t>(f.gcount()));
    return true;
}

std::vector<fs::path> list_files_sorted(const fs::path& dir, const std::string& suffix,
                                        bool recursive) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (!fs::exists(dir, ec)) return out;
    if (recursive) {
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec),
             end;
             it != end; it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string name = it->path().filename().string();
            if (!suffix.empty() && name.size() >= suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            out.push_back(it->path());
        }
    } else {
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) break;
            if (!it->is_regular_file(ec)) continue;
            const std::string name = it->path().filename().string();
            if (!suffix.empty() && name.size() >= suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            out.push_back(it->path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<fs::path> list_dirs_sorted(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (it->is_directory(ec)) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string join_path(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    return (fs::path(dir) / name).string();
}

}  // namespace

std::string diag_bundle_name(int64_t now_ms) {
    const CivilTime ct = civil_from_ms_local(now_ms);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "diag-%04d%02d%02d-%02d%02d%02d.zip", ct.year, ct.month, ct.day,
                  ct.hour, ct.minute, ct.second);
    return buf;
}

std::string mask_ip_for_sysinfo(const std::string& ip) {
    if (ip.empty()) return ip;
    if (ip.rfind("127.", 0) == 0 || ip == "::1") return ip;  // 回环地址不脱敏
    const size_t colon = ip.find(':');
    if (colon != std::string::npos) {
        // IPv6：保留前两组，其余以 ::* 代替
        std::vector<std::string> groups;
        size_t start = 0;
        std::string s = ip;
        size_t p = 0;
        while (groups.size() < 2 && (p = s.find(':', start)) != std::string::npos) {
            groups.push_back(s.substr(start, p - start));
            start = p + 1;
        }
        if (groups.empty()) return "*";
        std::string out = groups.size() >= 2 ? groups[0] + ":" + groups[1] : groups[0];
        return out + "::*";
    }
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        const size_t dot = ip.find('.', start);
        if (dot == std::string::npos) {
            parts.push_back(ip.substr(start));
            break;
        }
        parts.push_back(ip.substr(start, dot - start));
        start = dot + 1;
    }
    if (parts.size() != 4) return "*";
    return parts[0] + "." + parts[1] + ".*.*";
}

Json sanitize_settings_for_diag(const Json& settings) {
    if (settings.is_object()) {
        Json out = Json::object();
        for (const auto& kv : settings.members()) {
            if (is_sensitive_key(kv.first)) continue;
            if (kv.second.is_object() || kv.second.is_array()) {
                out[kv.first] = sanitize_settings_for_diag(kv.second);
            } else if (kv.second.is_string()) {
                out[kv.first] = Json(mask_text_line(kv.second.as_string()));
            } else {
                out[kv.first] = kv.second;
            }
        }
        return out;
    }
    if (settings.is_array()) {
        Json out = Json::array();
        for (const Json& item : settings.items()) {
            if (item.is_object() || item.is_array()) {
                out.push_back(sanitize_settings_for_diag(item));
            } else if (item.is_string()) {
                out.push_back(Json(mask_text_line(item.as_string())));
            } else {
                out.push_back(item);
            }
        }
        return out;
    }
    if (settings.is_string()) return Json(mask_text_line(settings.as_string()));
    return settings;
}

std::string pcap_filter_window(const std::string& pcap_bytes, int64_t from_ms, int64_t to_ms,
                               int* packets_out) {
    if (packets_out) *packets_out = 0;
    if (pcap_bytes.size() < 24) return "";
    // 仅处理本模块 SipPcapWriter 写出的小端微秒 pcap（magic 0xa1b2c3d4）
    if (rd32(pcap_bytes, 0) != 0xa1b2c3d4u) return "";
    const bool all = (from_ms <= 0 && to_ms <= 0);
    std::string out = pcap_bytes.substr(0, 24);
    size_t pos = 24;
    int count = 0;
    while (pos + 16 <= pcap_bytes.size()) {
        const uint32_t sec = rd32(pcap_bytes, pos);
        const uint32_t usec = rd32(pcap_bytes, pos + 4);
        const uint32_t incl = rd32(pcap_bytes, pos + 8);
        if (incl > 0x01000000u || pos + 16 + incl > pcap_bytes.size()) break;
        const int64_t ts_ms = static_cast<int64_t>(sec) * 1000 + static_cast<int64_t>(usec) / 1000;
        const bool in = all || (ts_ms >= from_ms && ts_ms <= to_ms);
        if (in) {
            out.append(pcap_bytes, pos, 16 + incl);
            ++count;
        }
        pos += 16 + incl;
    }
    if (packets_out) *packets_out = count;
    return out;
}

BundleResult build_diag_bundle(const BundleRequest& req) {
    BundleResult res;
    const int64_t now = req.now_ms > 0 ? req.now_ms : SystemClock().now_ms();
    if (req.diag_dir.empty()) {
        res.error = "未配置日志目录";
        return res;
    }
    std::error_code ec;
    fs::create_directories(req.diag_dir, ec);
    if (ec) {
        res.error = "无法创建日志目录";
        return res;
    }

    std::vector<ZipEntry> entries;
    std::string log_text;
    DiagLog fmt;  // 仅用于 format_entry（无状态，不写盘）

    if (req.single_call) {
        // ---- 单通导出：时间窗内日志 / AI 通讯 / 转写 / 裁剪后的 pcap ----
        int lines = 0;
        for (const auto& e : req.recent_entries) {
            if (req.from_ms > 0 && e.ts_ms < req.from_ms) continue;
            if (req.to_ms > 0 && e.ts_ms > req.to_ms) continue;
            log_text += mask_text_line(fmt.format_entry(e)) + "\n";
            ++lines;
        }
        entries.push_back(ZipEntry{"logs/call.log", log_text});
        res.log_files = 1;
        res.log_bytes = log_text.size();

        std::string ai_text;
        for (const auto& e : req.recent_entries) {
            if (e.module != "ai" && e.module != "asr") continue;
            if (req.from_ms > 0 && e.ts_ms < req.from_ms) continue;
            if (req.to_ms > 0 && e.ts_ms > req.to_ms) continue;
            ai_text += "[" + std::string(level_name(e.level)) + "] " + mask_text_line(e.message) + "\n";
            ++res.ai_events;
        }
        if (!ai_text.empty() || res.ai_events > 0) {
            entries.push_back(ZipEntry{"ai/ws_events.log", ai_text});
        }
        entries.push_back(ZipEntry{"transcript.txt", req.transcript_text});

        // pcap 裁剪（diag_dir 与 diag_dir/pcap 两处查找）
        std::vector<fs::path> pcap_candidates;
        const std::string pcap_dir = req.pcap_dir.empty() ? req.diag_dir : req.pcap_dir;
        for (const std::string& d : {pcap_dir, join_path(req.diag_dir, "pcap")}) {
            for (const auto& f : list_files_sorted(d, ".pcap", false)) {
                if (std::find(pcap_candidates.begin(), pcap_candidates.end(), f) ==
                    pcap_candidates.end()) {
                    pcap_candidates.push_back(f);
                }
            }
        }
        size_t budget = req.max_pcap_bytes;
        std::set<std::string> used_names;
        for (const auto& f : pcap_candidates) {
            if (budget == 0) break;
            std::string bytes;
            if (!read_file_capped(f.string(), budget, &bytes)) continue;
            int pkts = 0;
            std::string clipped = pcap_filter_window(bytes, req.from_ms, req.to_ms, &pkts);
            if (pkts <= 0 || clipped.size() <= 24) continue;
            std::string name = f.filename().string();
            std::string zip_name = "pcap/" + name;
            int n = 1;
            while (used_names.count(zip_name)) {
                zip_name = "pcap/" + name + "." + std::to_string(++n);
            }
            used_names.insert(zip_name);
            budget -= std::min(budget, clipped.size());
            entries.push_back(ZipEntry{zip_name, clipped});
            ++res.pcap_files;
            res.pcap_packets += pkts;
        }
    } else {
        // ---- 手动导出：最近调试日志 + incidents + 全部抓包 ----
        size_t budget = req.max_log_bytes;
        std::set<std::string> used_names;
        for (const auto& f : list_files_sorted(req.diag_dir, ".log", false)) {
            if (budget == 0) break;
            const std::string name = f.filename().string();
            if (name.rfind("calldesk-", 0) != 0) continue;  // 仅调试日志（含滚动后缀）
            std::string bytes;
            if (!read_file_capped(f.string(), budget, &bytes)) continue;
            budget -= std::min(budget, bytes.size());
            entries.push_back(ZipEntry{"logs/" + name, bytes});
            ++res.log_files;
            res.log_bytes += bytes.size();
        }
        if (res.log_files == 0) {
            // 磁盘日志尚未落盘（或未开启）：退回内存实时缓冲
            for (const auto& e : req.recent_entries) {
                log_text += mask_text_line(fmt.format_entry(e)) + "\n";
            }
            if (!log_text.empty()) {
                entries.push_back(ZipEntry{"logs/debug.log", log_text});
                res.log_files = 1;
                res.log_bytes = log_text.size();
            }
        }

        // incidents/：异常自动保留目录（不受普通清理影响）
        const std::string inc_root = join_path(req.diag_dir, "incidents");
        size_t inc_budget = std::min<size_t>(req.max_log_bytes, 10u * 1024u * 1024u);
        for (const auto& d : list_dirs_sorted(inc_root)) {
            if (inc_budget == 0) break;
            const std::string dname = d.filename().string();
            int files_added = 0;
            for (const auto& f : list_files_sorted(d, "", false)) {
                if (inc_budget == 0) break;
                std::string bytes;
                if (!read_file_capped(f.string(), inc_budget, &bytes)) continue;
                inc_budget -= std::min(inc_budget, bytes.size());
                entries.push_back(ZipEntry{"incidents/" + dname + "/" + f.filename().string(), bytes});
                ++files_added;
            }
            if (files_added > 0) ++res.incident_dirs;
        }

        // pcap/：diag_dir、diag_dir/pcap、pcap_dir 三处
        std::vector<fs::path> pcap_candidates;
        const std::string pcap_dir = req.pcap_dir.empty() ? req.diag_dir : req.pcap_dir;
        for (const std::string& d : {pcap_dir, join_path(req.diag_dir, "pcap")}) {
            for (const auto& f : list_files_sorted(d, ".pcap", false)) {
                if (std::find(pcap_candidates.begin(), pcap_candidates.end(), f) ==
                    pcap_candidates.end()) {
                    pcap_candidates.push_back(f);
                }
            }
        }
        size_t pcap_budget = req.max_pcap_bytes;
        for (const auto& f : pcap_candidates) {
            if (pcap_budget == 0) break;
            std::string bytes;
            if (!read_file_capped(f.string(), pcap_budget, &bytes)) continue;
            int pkts = 0;
            pcap_filter_window(bytes, 0, 0, &pkts);
            pcap_budget -= std::min(pcap_budget, bytes.size());
            std::string name = f.filename().string();
            std::string zip_name = "pcap/" + name;
            int n = 1;
            while (used_names.count(zip_name)) zip_name = "pcap/" + name + "." + std::to_string(++n);
            used_names.insert(zip_name);
            entries.push_back(ZipEntry{zip_name, bytes});
            ++res.pcap_files;
            res.pcap_packets += pkts;
        }
    }

    // config.json：脱敏后的配置快照
    Json config_snapshot = sanitize_settings_for_diag(req.settings_snapshot);
    if (!config_snapshot.is_object()) config_snapshot = Json::object();
    entries.push_back(ZipEntry{"config.json", config_snapshot.dump(2) + "\n"});

    // sysinfo.json
    Json sysinfo = req.sysinfo.is_object() ? req.sysinfo : Json::object();
    sysinfo["app_version"] = req.app_version;
    sysinfo["build"] = req.build;
    if (!req.platform.empty()) sysinfo["platform"] = req.platform;
    if (!req.arch.empty()) sysinfo["arch"] = req.arch;
    entries.push_back(ZipEntry{"sysinfo.json", sysinfo.dump(2) + "\n"});

    // manifest.json（列明全部文件、时间、原因与摘要）
    Json manifest = Json::object();
    manifest["schema"] = 1;
    manifest["package"] = "calldesk-diagnostics";
    manifest["reason"] = req.reason;
    manifest["generated_at"] = iso8601_utc(now);
    manifest["app_version"] = req.app_version;
    manifest["build"] = req.build;
    manifest["platform"] = req.platform;
    manifest["arch"] = req.arch;
    manifest["node_name"] = req.node_name;
    manifest["instance_id"] = req.instance_id;
    manifest["sip_capture"] = req.sip_capture_on;
    manifest["debug_log"] = req.debug_log_on;
    manifest["single_call"] = req.single_call;
    if (req.single_call) {
        manifest["call_id"] = req.call_id;
        manifest["record_id"] = req.record_id;
        manifest["number"] = mask_text_line(req.number);
        Json window = Json::object();
        window["from"] = req.from_ms > 0 ? iso8601_utc(req.from_ms) : "";
        window["to"] = req.to_ms > 0 ? iso8601_utc(req.to_ms) : "";
        manifest["window"] = window;
        manifest["transcript_segments"] = req.transcript_segments;
    }
    Json summary = Json::object();
    summary["log_files"] = res.log_files;
    summary["log_bytes"] = static_cast<int64_t>(res.log_bytes);
    summary["pcap_files"] = res.pcap_files;
    summary["pcap_packets"] = res.pcap_packets;
    summary["incident_dirs"] = res.incident_dirs;
    summary["ai_events"] = res.ai_events;
    manifest["summary"] = summary;
    Json files = Json::array();
    for (const auto& e : entries) {
        Json f = Json::object();
        f["path"] = e.name;
        f["size"] = static_cast<int64_t>(e.data.size());
        files.push_back(f);
    }
    {
        Json self = Json::object();
        self["path"] = "manifest.json";
        self["size"] = 0;  // 自身大小打包后回填会变化，标注为 0
        files.push_back(self);
    }
    manifest["files"] = files;

    entries.insert(entries.begin(), ZipEntry{"manifest.json", manifest.dump(2) + "\n"});

    // 文件名冲突（同一秒多次导出）：追加 -2/-3 后缀
    std::string zip_name = diag_bundle_name(now);
    std::string zip_path = join_path(req.diag_dir, zip_name);
    int suffix = 1;
    while (fs::exists(zip_path, ec)) {
        const std::string stem = zip_name.substr(0, zip_name.size() - 4);
        zip_name = stem + "-" + std::to_string(++suffix) + ".zip";
        zip_path = join_path(req.diag_dir, zip_name);
    }
    std::string err;
    if (!write_zip_file(zip_path, entries, &err)) {
        res.error = err.empty() ? "写入文件失败" : err;
        return res;
    }
    res.ok = true;
    res.path = zip_path;
    res.zip_name = zip_name;
    std::error_code sz_ec;
    res.size_bytes = static_cast<uint64_t>(fs::file_size(zip_path, sz_ec));
    return res;
}

}  // namespace calldesk::diagnostics
