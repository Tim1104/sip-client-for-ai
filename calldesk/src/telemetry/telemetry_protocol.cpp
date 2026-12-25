// SPDX-License-Identifier: GPL-3.0-or-later
#include "telemetry/telemetry_protocol.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <sys/stat.h>

#include "core/crypto.h"
#include "core/rules/config_rules.h"
#include "core/time_util.h"

namespace calldesk::telemetry {

namespace {

bool is_digits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

bool is_digits_len(const std::string& s, size_t lo, size_t hi) {
    return is_digits(s) && s.size() >= lo && s.size() <= hi;
}

bool is_hhmm(const std::string& s) {
    if (s.size() != 5 || s[2] != ':') return false;
    const auto d = [](char c) { return c >= '0' && c <= '9'; };
    if (!d(s[0]) || !d(s[1]) || !d(s[3]) || !d(s[4])) return false;
    const int hh = (s[0] - '0') * 10 + (s[1] - '0');
    const int mm = (s[3] - '0') * 10 + (s[4] - '0');
    return hh >= 0 && hh <= 23 && mm >= 0 && mm <= 59;
}

// 数字或 数字-数字，逗号分隔；用于白/黑名单
bool is_range_list(const std::string& s, size_t max_len) {
    if (s.empty() || s.size() > max_len) return false;
    bool need_digit = true;
    bool after_dash = false;
    bool dash_used = false;
    bool has_digit_in_token = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c >= '0' && c <= '9') {
            need_digit = false;
            has_digit_in_token = true;
            continue;
        }
        if (c == '-') {
            if (need_digit || dash_used || after_dash) return false;
            dash_used = true;
            after_dash = true;
            need_digit = true;
            continue;
        }
        if (c == ',') {
            if (need_digit || !has_digit_in_token) return false;
            need_digit = true;
            dash_used = false;
            after_dash = false;
            has_digit_in_token = false;
            continue;
        }
        return false;
    }
    return !need_digit && has_digit_in_token;
}

// 纯数字逗号分隔（failover：不允许区间）
bool is_plain_number_csv(const std::string& s, size_t max_len) {
    if (s.empty() || s.size() > max_len) return false;
    bool prev_comma = true;
    for (char c : s) {
        if (c >= '0' && c <= '9') {
            prev_comma = false;
        } else if (c == ',') {
            if (prev_comma) return false;
            prev_comma = true;
        } else {
            return false;
        }
    }
    return !prev_comma;
}

bool is_iana_timezone(const std::string& s) {
    if (s.empty() || s.size() > 64 || s[0] == '/' || s.back() == '/') return false;
    bool has_slash = false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '/') {
            has_slash = true;
            if (i == 0 || s[i - 1] == '/') return false;
            continue;
        }
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '+' || c == '-')) {
            return false;
        }
    }
    (void)has_slash;
    // 优先查系统 tzdata（macOS / Linux）；Windows 或缺少 tzdata 时回退内置常用时区表
    static const char* kZoneDirs[] = {"/usr/share/zoneinfo/", "/usr/share/lib/zoneinfo/",
                                      "/var/db/timezone/zoneinfo/"};
    for (const char* dir : kZoneDirs) {
        struct stat st;
        const std::string path = std::string(dir) + s;
        if (::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) return true;
    }
    static const std::set<std::string> kKnown = {
        "UTC",          "Etc/UTC",              "Etc/GMT",           "Asia/Shanghai",
        "Asia/Chongqing", "Asia/Harbin",        "Asia/Urumqi",       "Asia/Hong_Kong",
        "Asia/Macau",   "Asia/Taipei",          "Asia/Tokyo",        "Asia/Seoul",
        "Asia/Singapore","Asia/Kuala_Lumpur",   "Asia/Bangkok",      "Asia/Ho_Chi_Minh",
        "Asia/Jakarta", "Asia/Manila",          "Asia/Kolkata",      "Asia/Calcutta",
        "Asia/Karachi", "Asia/Dhaka",           "Asia/Dubai",        "Asia/Riyadh",
        "Asia/Jerusalem", "Asia/Istanbul",      "Europe/London",     "Europe/Dublin",
        "Europe/Paris", "Europe/Berlin",        "Europe/Madrid",     "Europe/Rome",
        "Europe/Amsterdam", "Europe/Brussels",  "Europe/Vienna",     "Europe/Warsaw",
        "Europe/Prague", "Europe/Stockholm",    "Europe/Oslo",       "Europe/Helsinki",
        "Europe/Athens", "Europe/Moscow",       "Europe/Kyiv",       "Europe/Kiev",
        "Europe/Lisbon", "Europe/Zurich",       "America/New_York",  "America/Chicago",
        "America/Denver", "America/Phoenix",    "America/Los_Angeles","America/Anchorage",
        "America/Toronto", "America/Vancouver", "America/Mexico_City","America/Chicago",
        "America/Sao_Paulo", "America/Argentina/Buenos_Aires", "America/Bogota",
        "America/Lima", "America/Santiago",     "America/Caracas",   "Australia/Sydney",
        "Australia/Melbourne", "Australia/Brisbane", "Australia/Perth", "Australia/Adelaide",
        "Pacific/Auckland", "Pacific/Fiji",     "Pacific/Honolulu",  "Africa/Cairo",
        "Africa/Johannesburg", "Africa/Lagos",  "Africa/Nairobi",    "Africa/Casablanca",
    };
    return kKnown.count(s) > 0;
}

Json null_or(int64_t v) { return v < 0 ? Json() : Json(static_cast<int64_t>(v)); }
Json null_or_str(const std::string& s) { return s.empty() ? Json() : Json(s); }

}  // namespace

int backoff_seconds(int failures) {
    if (failures <= 0) return 0;
    const int exp = failures - 1 > 10 ? 10 : failures - 1;
    const int v = 5 * (1 << exp);
    return v > 300 ? 300 : v;
}

int64_t apply_jitter_ms(int64_t base_ms, double factor, double rand01) {
    if (factor < 0.0) factor = 0.0;
    if (factor > 0.5) factor = 0.5;
    if (rand01 < 0.0) rand01 = 0.0;
    if (rand01 > 1.0) rand01 = 1.0;
    const double mult = 1.0 + factor * (2.0 * rand01 - 1.0);
    const int64_t out = static_cast<int64_t>(std::llround(static_cast<double>(base_ms) * mult));
    return out < 1000 ? 1000 : out;
}

int64_t heartbeat_wait_ms(int interval_sec, int consecutive_failures, double jitter,
                          double rand01) {
    int64_t base = static_cast<int64_t>(interval_sec) * 1000;
    if (consecutive_failures > 0) {
        const int64_t bo = static_cast<int64_t>(backoff_seconds(consecutive_failures)) * 1000;
        if (bo > base) base = bo;
    }
    return apply_jitter_ms(base, jitter, rand01);
}

int64_t events_wait_ms(int report_interval_sec, int consecutive_failures, bool batch_full,
                       double jitter, double rand01) {
    // 正常：report_interval；连续失败：backoff(n)（5/10/20/.../300 秒）；满批仍有待投递：1 秒
    int64_t base = static_cast<int64_t>(report_interval_sec) * 1000;
    if (consecutive_failures > 0) {
        base = static_cast<int64_t>(backoff_seconds(consecutive_failures)) * 1000;
    }
    if (batch_full) base = 1000;
    return apply_jitter_ms(base, jitter, rand01);
}

std::string join_relay_url(const std::string& base, const std::string& path) {
    std::string b = base;
    while (!b.empty() && b.back() == '/') b.pop_back();
    std::string p = path;
    if (p.empty() || p[0] != '/') p = "/" + p;
    return b + p;
}

Json build_heartbeat_body(const HeartbeatInput& in) {
    Json root = Json::object();
    root["instance_id"] = Json(in.instance_id);
    root["sent_at"] = Json(iso8601_utc(in.sent_at_ms));
    root["started_at"] = Json(iso8601_utc(in.started_at_ms));
    root["app_version"] = Json(in.app_version);

    // 真实 sip-relay 校验：runtime 仅接受 platform ∈ {linux, windows}，
    // 且必须含 architecture 与 release_identity；其余平台（如 macOS darwin）
    // 按参考实现的 runtime_identity() 语义上报 null（字段可选）。
    if (in.platform == "linux" || in.platform == "windows") {
        Json runtime = Json::object();
        runtime["platform"] = Json(in.platform);
        runtime["arch"] = Json(in.arch);
        runtime["release"] = Json(in.runtime_release);
        runtime["revision"] = Json(in.runtime_revision);
        runtime["architecture"] = Json(in.arch);
        std::string identity = "calldesk/" + in.runtime_release;
        if (!in.runtime_revision.empty()) identity += "+" + in.runtime_revision;
        runtime["release_identity"] = Json(identity);
        root["runtime"] = runtime;
    } else {
        root["runtime"] = Json();
    }

    Json sip = Json::object();
    sip["registered"] = Json(in.sip_registered);
    sip["active_calls"] = Json(in.active_calls);
    root["sip"] = sip;

    if (!in.outbox_available) {
        root["outbox"] = Json();
    } else {
        Json ob = Json::object();
        ob["pending"] = Json(in.outbox_pending);
        ob["oldest_pending_age_s"] = Json(in.oldest_pending_age_s);
        ob["rejected"] = Json(in.outbox_rejected);
        ob["dropped"] = Json(in.dropped);
        ob["write_errors"] = Json(in.write_errors);
        ob["last_success_at"] = in.last_success_at_ms > 0
                                    ? Json(iso8601_utc(in.last_success_at_ms))
                                    : Json();
        ob["last_error"] = null_or_str(in.last_error);
        root["outbox"] = ob;
    }

    Json manifest = Json::object();
    manifest["applied_version"] = null_or(in.applied_version);
    manifest["rejected_version"] = null_or(in.rejected_version);
    manifest["error"] = null_or_str(in.manifest_error);
    root["manifest"] = manifest;

    Json relay = Json::object();
    relay["heartbeat_interval_seconds"] = Json(in.heartbeat_interval_seconds);
    relay["report_interval_seconds"] = Json(in.report_interval_seconds);
    relay["report_enabled"] = Json(in.report_enabled);
    root["relay"] = relay;
    return root;
}

bool parse_heartbeat_response(const std::string& body, int* manifest_version) {
    if (manifest_version) *manifest_version = -1;
    Json j;
    if (!Json::parse(body, j) || !j.is_object()) return false;
    const Json* v = j.find("manifest_version");
    if (!v || v->is_null()) return true;
    if (!v->is_int()) return false;
    if (manifest_version) *manifest_version = static_cast<int>(v->as_int());
    return true;
}

Json build_events_body(const std::string& instance_id, const std::vector<OutboxEvent>& events) {
    Json root = Json::object();
    root["instance_id"] = Json(instance_id);
    Json arr = Json::array();
    for (const auto& e : events) {
        Json o = Json::object();
        o["event_id"] = Json(e.event_id);
        o["type"] = Json(e.type);
        o["schema_version"] = Json(e.schema_version);
        o["occurred_at"] = Json(iso8601_utc(e.occurred_at_ms));
        o["payload"] = e.payload;
        arr.push_back(o);
    }
    root["events"] = arr;
    return root;
}

bool parse_events_response(const std::string& body, std::map<std::string, EventOutcome>& out) {
    out.clear();
    Json j;
    if (!Json::parse(body, j) || !j.is_object()) return false;
    const Json* results = j.find("results");
    if (!results || !results->is_array()) return false;
    for (const Json& item : results->items()) {
        if (!item.is_object()) return false;
        const Json* id = item.find("event_id");
        const Json* oc = item.find("outcome");
        if (!id || !id->is_string() || !oc || !oc->is_string()) return false;
        EventOutcome eo;
        eo.outcome = oc->as_string();
        if (eo.outcome != "accepted" && eo.outcome != "duplicate" && eo.outcome != "rejected") {
            return false;
        }
        if (const Json* rs = item.find("reason"); rs && rs->is_string()) eo.reason = rs->as_string();
        out[id->as_string()] = eo;
    }
    return true;
}

Json build_transfer_payload(const CallRecord& r) {
    Json t = Json::object();
    t["requested"] = Json(r.transfer_requested);
    t["trigger"] = null_or_str(r.transfer_trigger);
    t["result"] = null_or_str(r.transfer_result);
    t["target"] = null_or_str(r.transfer_target);
    t["attempts"] = Json(r.transfer_attempts);
    t["method"] = null_or_str(r.transfer_method);
    return t;
}

Json build_call_record_payload(const CallRecord& r, const std::string& agent_id) {
    Json p = Json::object();
    // 平台校验要求 UUID：把内部通话 ID（c-xxxxxxxx）映射为稳定 UUID，
    // 与 AI 建连请求头 X-SIP-Call-UUID 使用同一映射（core/crypto.h stable_call_uuid）。
    p["call_id"] = Json(stable_call_uuid(r.id));
    p["agent_id"] = agent_id.empty() ? Json() : Json(rules::normalize_uuid(agent_id));
    p["sip_call_id"] = null_or_str(r.call_id);
    p["caller"] = Json(r.number);
    p["caller_kind"] = Json(r.caller_kind.empty() ? "unknown" : r.caller_kind);
    p["called"] = null_or_str(r.called);

    const bool answered = r.outcome == "completed" || r.outcome == "transferred" ||
                          (r.duration_sec > 0 && r.ended_at > 0);
    const int64_t answered_at = answered && r.started_at > 0
                                    ? r.started_at + static_cast<int64_t>(r.ring_sec) * 1000
                                    : 0;
    p["invited_at"] = r.started_at > 0 ? Json(iso8601_utc(r.started_at)) : Json();
    p["answered_at"] = answered_at > 0 ? Json(iso8601_utc(answered_at)) : Json();
    p["ended_at"] = r.ended_at > 0 ? Json(iso8601_utc(r.ended_at)) : Json();
    p["setup_ms"] = answered ? Json(static_cast<int64_t>(r.ring_sec) * 1000) : Json();
    p["talk_s"] = Json(r.duration_sec);
    p["duration_s"] = (r.ended_at > 0 && r.started_at > 0)
                          ? Json((r.ended_at - r.started_at) / 1000)
                          : Json();

    p["outcome"] = Json(r.outcome);
    // 真实 sip-relay 校验 end_reason 必须为枚举值（不接受 null）；本地呼出/拒接未记录时按 outcome 兜底
    std::string wire_end_reason = r.end_reason;
    if (wire_end_reason.empty()) {
        if (r.outcome == "completed" || r.outcome == "transferred") {
            wire_end_reason = "caller_hangup";
        } else if (r.outcome == "rejected") {
            wire_end_reason = "busy";
        } else if (r.outcome == "interrupted") {
            wire_end_reason = "shutdown";
        } else {
            wire_end_reason = "error";
        }
    }
    p["end_reason"] = Json(wire_end_reason);
    p["sip_final_status"] = Json(r.sip_final_status);
    p["failure_stage"] = null_or_str(r.failure_stage);
    p["error_class"] = null_or_str(r.error_class);
    // 真实 sip-relay 校验 in_business_hours 必须为 bool（不接受 null）；未知按 false
    p["in_business_hours"] = Json(r.in_business_hours > 0);
    p["config_version"] = r.config_version >= 0 ? Json(r.config_version) : Json();
    p["backend_connect_ms"] = r.backend_connect_ms >= 0 ? Json(r.backend_connect_ms) : Json();
    p["first_audio_ms"] = r.first_audio_ms >= 0 ? Json(r.first_audio_ms) : Json();
    p["user_turns"] = Json(r.user_turns);
    p["ai_responses"] = Json(r.ai_responses);
    p["interruptions"] = Json(r.interruptions);
    {
        Json tools;
        if (!Json::parse(r.tool_calls_json, tools) || !tools.is_object()) tools = Json::object();
        p["tool_calls"] = tools;
    }
    p["transfer"] = build_transfer_payload(r);
    {
        Json media = Json::object();
        media["codec"] = null_or_str(r.codec);
        media["rx_packets"] = Json(r.rx_packets);
        media["tx_packets"] = Json(r.tx_packets);
        media["rx_lost"] = Json(r.rx_lost);
        media["jitter_ms"] = Json(r.jitter_ms);
        p["media"] = media;
    }
    return p;
}

Json default_settings_baseline(const std::string& local_agent_id) {
    Json s = Json::object();
    s["pipecat_agent_id"] = rules::is_uuid(local_agent_id)
                                ? Json(rules::normalize_uuid(local_agent_id))
                                : Json();
    s["business_hours_start"] = Json("09:00");
    s["business_hours_end"] = Json("18:00");
    s["business_timezone"] = Json("Asia/Shanghai");
    s["transfer_extension"] = Json("8005");
    s["transfer_method"] = Json("refer");
    s["transfer_on_hold"] = Json(false);
    s["allow_dynamic_transfer_target"] = Json(true);
    s["enable_wakeup_transfer"] = Json(true);
    s["transfer_allowed_extensions"] = Json();
    s["transfer_blocked_extensions"] = Json();
    s["transfer_extension_min_length"] = Json(3);
    s["transfer_extension_max_length"] = Json(6);
    s["transfer_failover_extensions"] = Json();
    s["transfer_failover_timeout"] = Json(20);
    s["max_concurrent_calls"] = Json(1);
    s["busy_redirect_extension"] = Json();
    s["wakeup_transfer_extension"] = Json();
    s["max_call_duration"] = Json(300);
    return s;
}

Json relay_baseline(int heartbeat_interval_sec, int report_interval_sec, bool report_enabled) {
    Json r = Json::object();
    r["heartbeat_interval_seconds"] = Json(heartbeat_interval_sec);
    r["report_interval_seconds"] = Json(report_interval_sec);
    r["report_enabled"] = Json(report_enabled);
    return r;
}

Json build_deployment_state_payload(const DeploymentBaseline& b) {
    Json p = Json::object();
    p["app_version"] = Json(b.app_version);
    // 真实 sip-relay 的 deployment.state 载荷要求 python 字段（字符串，运行时标识）；
    // Qt 客户端无 Python，写 qt 运行时版本；保留 runtime 兼容旧字段。
    p["python"] = Json("qt6");
    p["runtime"] = Json(b.runtime_release + "+" + b.runtime_revision);
    p["platform"] = Json(b.platform);
    p["provider_api_available"] = Json(b.provider_api_available);
    Json base = Json::object();
    base["settings"] = b.settings_baseline;
    base["relay"] = b.relay_baseline;
    p["baseline"] = base;
    return p;
}

std::string deployment_state_hash(const Json& payload) {
    return sha256_hex(payload.canonical());
}

bool validate_manifest(const Json& doc, ManifestOverrides* out, std::string* error_code) {
    auto reject = [error_code](const std::string& code) {
        if (error_code) *error_code = code;
        return false;
    };
    if (error_code) error_code->clear();
    if (!doc.is_object()) return reject("invalid-manifest");
    const Json* ver = doc.find("version");
    if (!ver || !ver->is_int() || ver->as_int() < 1) return reject("invalid-manifest");
    const Json* settings_v = doc.find("settings");
    const Json* relay_v = doc.find("relay");
    if (!settings_v || !settings_v->is_object() || !relay_v || !relay_v->is_object()) {
        return reject("invalid-manifest");
    }

    ManifestOverrides res;
    res.version = static_cast<int>(ver->as_int());

    auto invalid = [&reject](const std::string& key) {
        return reject("invalid-value:" + key);
    };

    // ---- settings 19 键 ----
    for (const auto& kv : settings_v->members()) {
        const std::string& k = kv.first;
        const Json& v = kv.second;
        if (k == "pipecat_agent_id") {
            if (!v.is_string() || !rules::is_uuid(v.as_string())) return invalid(k);
            res.settings[k] = Json(rules::normalize_uuid(v.as_string()));
        } else if (k == "business_hours_start" || k == "business_hours_end") {
            if (!v.is_string() || !is_hhmm(v.as_string())) return invalid(k);
            res.settings[k] = v;
        } else if (k == "business_timezone") {
            if (!v.is_string() || !is_iana_timezone(v.as_string())) return invalid(k);
            res.settings[k] = v;
        } else if (k == "transfer_extension") {
            if (!v.is_string() || !is_digits_len(v.as_string(), 1, 15)) return invalid(k);
            res.settings[k] = v;
        } else if (k == "transfer_method") {
            if (!v.is_string() || (v.as_string() != "refer" && v.as_string() != "api")) {
                return invalid(k);
            }
            res.settings[k] = v;
        } else if (k == "transfer_on_hold" || k == "allow_dynamic_transfer_target" ||
                   k == "enable_wakeup_transfer") {
            if (!v.is_bool()) return invalid(k);
            res.settings[k] = v;
        } else if (k == "transfer_allowed_extensions" || k == "transfer_blocked_extensions") {
            if (v.is_null()) {
                res.settings[k] = Json();
            } else if (v.is_string() && is_range_list(v.as_string(), 512)) {
                res.settings[k] = v;
            } else {
                return invalid(k);
            }
        } else if (k == "transfer_extension_min_length" || k == "transfer_extension_max_length") {
            if (!v.is_int() || v.as_int() < 1 || v.as_int() > 15) return invalid(k);
            res.settings[k] = v;
        } else if (k == "transfer_failover_extensions") {
            if (v.is_null()) {
                res.settings[k] = Json();
            } else if (v.is_string() && is_plain_number_csv(v.as_string(), 256)) {
                res.settings[k] = v;
            } else {
                return invalid(k);
            }
        } else if (k == "transfer_failover_timeout") {
            if (!v.is_int() || v.as_int() < 5 || v.as_int() > 120) return invalid(k);
            res.settings[k] = v;
        } else if (k == "max_concurrent_calls") {
            if (!v.is_int() || v.as_int() < 1 || v.as_int() > 50) return invalid(k);
            res.settings[k] = v;
        } else if (k == "busy_redirect_extension" || k == "wakeup_transfer_extension") {
            if (v.is_null()) {
                res.settings[k] = Json();
            } else if (v.is_string() && is_digits_len(v.as_string(), 1, 15)) {
                res.settings[k] = v;
            } else {
                return invalid(k);
            }
        } else if (k == "max_call_duration") {
            if (!v.is_int() || v.as_int() < 30 || v.as_int() > 7200) return invalid(k);
            res.settings[k] = v;
        } else {
            res.unknown_keys.push_back("settings." + k);
        }
    }
    // 生效后的 min/max 必须满足 min <= max（默认 3 / 6）
    {
        int min_len = 3;
        int max_len = 6;
        if (const Json* m = res.settings.find("transfer_extension_min_length"); m) {
            min_len = static_cast<int>(m->as_int());
        }
        if (const Json* m = res.settings.find("transfer_extension_max_length"); m) {
            max_len = static_cast<int>(m->as_int());
        }
        if (min_len > max_len) return reject("invalid-value:transfer_extension_min_length");
    }

    // ---- relay 3 键 ----
    for (const auto& kv : relay_v->members()) {
        const std::string& k = kv.first;
        const Json& v = kv.second;
        if (k == "heartbeat_interval_seconds") {
            if (!v.is_int() || v.as_int() < 10 || v.as_int() > 300) return invalid(k);
            res.relay[k] = v;
        } else if (k == "report_interval_seconds") {
            if (!v.is_int() || v.as_int() < 10 || v.as_int() > 3600) return invalid(k);
            res.relay[k] = v;
        } else if (k == "report_enabled") {
            if (!v.is_bool()) return invalid(k);
            res.relay[k] = v;
        } else {
            res.unknown_keys.push_back("relay." + k);
        }
    }

    if (out) *out = res;
    return true;
}

bool extension_in_ranges(const std::string& ranges, const std::string& ext) {
    if (ranges.empty() || !is_digits(ext)) return false;
    const long x = std::stol(ext);
    size_t pos = 0;
    while (pos <= ranges.size()) {
        const size_t comma = ranges.find(',', pos);
        std::string item = ranges.substr(pos, comma == std::string::npos ? std::string::npos
                                                                         : comma - pos);
        // 容错：容忍首尾多余的分隔符/连字符（平台手工配置常见），如 "1806-1810-" 或 "-1806-1810"
        while (!item.empty() && (item.back() == '-' || item.back() == ' ')) item.pop_back();
        while (!item.empty() && (item.front() == '-' || item.front() == ' ')) item.erase(item.begin());
        if (!item.empty()) {
            const size_t dash = item.find('-');
            if (dash == std::string::npos) {
                if (is_digits(item) && std::stol(item) == x) return true;
            } else {
                const std::string a = item.substr(0, dash);
                const std::string b = item.substr(dash + 1);
                if (is_digits(a) && is_digits(b)) {
                    long lo = std::stol(a), hi = std::stol(b);
                    if (lo > hi) std::swap(lo, hi);
                    if (x >= lo && x <= hi) return true;
                }
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return false;
}

}  // namespace calldesk::telemetry
