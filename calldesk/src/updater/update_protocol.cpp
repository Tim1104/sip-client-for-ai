// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater/update_protocol.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "core/rules/config_rules.h"
#include "core/time_util.h"

namespace calldesk::updater {

namespace {

constexpr int64_t kSourceZipMaxBytes = 16LL * 1024 * 1024;

bool is_lower_hex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool has_extra_keys(const Json& obj, const std::set<std::string>& allowed) {
    for (const auto& kv : obj.members()) {
        if (!allowed.count(kv.first)) return true;
    }
    return false;
}

std::string managed_artifact_path(const std::string& task_id) {
    return "/updates/" + task_id + "/artifact";
}

bool is_managed_artifact_url(const std::string& url) {
    const std::string prefix = "/updates/";
    const std::string suffix = "/artifact";
    if (url.size() <= prefix.size() + suffix.size()) return false;
    if (url.compare(0, prefix.size(), prefix) != 0) return false;
    if (url.compare(url.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    const std::string mid = url.substr(prefix.size(), url.size() - prefix.size() - suffix.size());
    return rules::is_uuid(mid);
}

bool is_https_artifact_url(const std::string& url) {
    if (url.size() <= 8 || url.compare(0, 8, "https://") != 0) return false;
    for (char c : url) {
        if (std::isspace(static_cast<unsigned char>(c)) != 0) return false;
    }
    if (url.find('#') != std::string::npos) return false;
    const std::string rest = url.substr(8);
    const size_t slash = rest.find('/');
    const std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    if (authority.empty()) return false;
    if (authority.find('@') != std::string::npos) return false;  // 禁止内嵌凭据
    if (authority[0] == ':') return false;
    return true;
}

}  // namespace

bool is_update_state(const std::string& state) {
    static const std::set<std::string> kStates = {
        kStateAccepted,  kStateDownloading, kStateDraining,  kStateInstalling,
        kStateVerifying, kStateRollingBack, kStateSucceeded, kStateFailed,
        kStateRolledBack, kStateRecoveryFailed,
    };
    return kStates.count(state) > 0;
}

bool is_terminal_state(const std::string& state) {
    return state == kStateSucceeded || state == kStateFailed || state == kStateRolledBack ||
           state == kStateRecoveryFailed;
}

bool is_valid_reason_code(const std::string& code) {
    if (code.empty() || code.size() > 64) return false;
    for (char c : code) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool parse_iso8601_utc(const std::string& s, int64_t* out_ms) {
    // YYYY-MM-DDTHH:MM:SS[.fff](Z|±HH:MM)
    if (s.size() < 20) return false;
    auto digits = [&](size_t pos, size_t len, int* out) {
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            const char c = s[pos + i];
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        *out = v;
        return true;
    };
    if (s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != 't') || s[13] != ':' ||
        s[16] != ':') {
        return false;
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
    if (!digits(0, 4, &y) || !digits(5, 2, &mo) || !digits(8, 2, &d) || !digits(11, 2, &h) ||
        !digits(14, 2, &mi) || !digits(17, 2, &sec)) {
        return false;
    }
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 60) return false;
    size_t pos = 19;
    int millis = 0;
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        size_t n = 0;
        int frac = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9' && n < 3) {
            frac = frac * 10 + (s[pos] - '0');
            ++pos;
            ++n;
        }
        while (n < 3) {
            frac *= 10;
            ++n;
        }
        // 跳过超过 3 位的小数
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
        millis = frac;
    }
    int offset_sec = 0;
    if (pos < s.size() && (s[pos] == 'Z' || s[pos] == 'z')) {
        ++pos;
    } else if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) {
        const int sign = s[pos] == '+' ? 1 : -1;
        ++pos;
        int oh = 0, om = 0;
        if (pos + 5 > s.size() || s[pos + 2] != ':') return false;
        if (!digits(pos, 2, &oh) || !digits(pos + 3, 2, &om)) return false;
        if (oh > 23 || om > 59) return false;
        offset_sec = sign * (oh * 3600 + om * 60);
        pos += 5;
    } else {
        return false;
    }
    if (pos != s.size()) return false;
    CivilTime ct;
    ct.year = y;
    ct.month = mo;
    ct.day = d;
    ct.hour = h;
    ct.minute = mi;
    ct.second = sec;
    const int64_t ms = ms_from_civil_utc(ct) + millis - static_cast<int64_t>(offset_sec) * 1000;
    if (out_ms) *out_ms = ms;
    return true;
}

bool parse_update_task(const Json& doc, UpdateTask* out, std::string* error) {
    auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (!doc.is_object()) return fail("bad-request");
    // 顶层字段：task_id + UpdateMetadata（额外字段禁止）
    static const std::set<std::string> kTop = {"task_id",  "target_version", "platform",
                                               "architecture", "expires_at", "artifact"};
    if (has_extra_keys(doc, kTop)) return fail("bad-request");
    for (const auto& k : kTop) {
        if (!doc.find(k)) return fail("bad-request");
    }
    UpdateTask t;
    const Json& tid = doc.at("task_id");
    if (!tid.is_string() || !rules::is_uuid(tid.as_string())) return fail("bad-request");
    t.task_id = rules::normalize_uuid(tid.as_string());

    const Json& tv = doc.at("target_version");
    if (!tv.is_string() || tv.as_string().empty() || tv.as_string().size() > 32) {
        return fail("bad-request");
    }
    t.target_version = tv.as_string();

    const Json& pf = doc.at("platform");
    if (!pf.is_string()) return fail("bad-request");
    t.platform = pf.as_string();

    const Json& ar = doc.at("architecture");
    if (!ar.is_string()) return fail("bad-request");
    t.architecture = ar.as_string();

    const Json& ex = doc.at("expires_at");
    if (!ex.is_string()) return fail("bad-request");
    if (!parse_iso8601_utc(ex.as_string(), &t.expires_at_ms)) return fail("bad-request");
    t.expires_at_raw = ex.as_string();

    const Json& art = doc.at("artifact");
    if (!art.is_object()) return fail("bad-request");
    const Json* kind = art.find("kind");
    if (!kind || !kind->is_string()) return fail("bad-request");
    t.artifact.kind = kind->as_string();

    if (t.platform != "windows" && t.platform != "linux" && t.platform != "macos") {
        return fail("bad-request");
    }

    static const std::set<std::string> kKinds = {
        "windows_zip", "docker_source", "docker_archive", "docker_image",
        "macos_pkg",   "macos_dmg",     "linux_deb",     "linux_appimage",
    };
    if (!kKinds.count(t.artifact.kind)) return fail("bad-request");

    if (t.artifact.kind == "docker_image") {
        static const std::set<std::string> kKeys = {"kind", "image"};
        if (has_extra_keys(art, kKeys)) return fail("bad-request");
        const Json* img = art.find("image");
        if (!img || !img->is_string()) return fail("bad-request");
        const std::string v = img->as_string();
        // registry/repository@sha256:<64 hex>（简化严格校验：含 / 与 @sha256:）
        const size_t at = v.find('@');
        if (v.size() > 1024 || at == std::string::npos || at == 0 ||
            at == std::string::npos || v.substr(0, at).find('/') == std::string::npos ||
            v.substr(at + 1).size() != 7 + 64 || v.compare(at + 1, 7, "sha256:") != 0 ||
            !is_lower_hex64(v.substr(at + 8))) {
            return fail("bad-request");
        }
        t.artifact.image = v;
    } else {
        static const std::set<std::string> kBaseKeys = {"kind", "url", "size_bytes", "sha256"};
        static const std::set<std::string> kArchiveKeys = {"kind", "url", "size_bytes", "sha256",
                                                           "image_id"};
        const bool archive = t.artifact.kind == "docker_archive";
        if (has_extra_keys(art, archive ? kArchiveKeys : kBaseKeys)) return fail("bad-request");
        const Json* url = art.find("url");
        const Json* size = art.find("size_bytes");
        const Json* sha = art.find("sha256");
        if (!url || !url->is_string() || !size || !size->is_int() || !sha || !sha->is_string()) {
            return fail("bad-request");
        }
        t.artifact.url = url->as_string();
        t.artifact.size_bytes = size->as_int();
        t.artifact.sha256 = sha->as_string();
        if (t.artifact.url.empty() || t.artifact.url.size() > 8192) return fail("bad-request");
        if (t.artifact.size_bytes <= 0) return fail("bad-request");
        if (!is_lower_hex64(t.artifact.sha256)) return fail("bad-request");
        if (archive) {
            const Json* iid = art.find("image_id");
            if (!iid || !iid->is_string()) return fail("bad-request");
            const std::string v = iid->as_string();
            if (v.size() != 7 + 64 || v.compare(0, 7, "sha256:") != 0 ||
                !is_lower_hex64(v.substr(7))) {
                return fail("bad-request");
            }
            t.artifact.image_id = v;
        }
        const bool managed = is_managed_artifact_url(t.artifact.url);
        const bool https = is_https_artifact_url(t.artifact.url);
        if (!managed && !https) return fail("bad-request");
        // 外部 URL 仅遗留 Windows 任务兼容
        if (!managed && t.platform != "windows") return fail("bad-request");
    }

    // platform × architecture × artifact.kind 组合校验
    bool combo_ok = false;
    if (t.platform == "windows") {
        combo_ok = t.artifact.kind == "windows_zip" && t.architecture == "x64";
    } else if (t.platform == "linux") {
        if (t.artifact.kind == "docker_source") {
            combo_ok = t.architecture == "amd64" && t.artifact.size_bytes <= kSourceZipMaxBytes &&
                       t.artifact.url == managed_artifact_path(t.task_id);
        } else if (t.artifact.kind == "docker_archive" || t.artifact.kind == "docker_image") {
            combo_ok = t.architecture == "amd64" || t.architecture == "arm64";
        } else if (t.artifact.kind == "linux_deb" || t.artifact.kind == "linux_appimage") {
            combo_ok = t.architecture == "amd64" || t.architecture == "arm64";
        }
    } else if (t.platform == "macos") {
        combo_ok = (t.artifact.kind == "macos_pkg" || t.artifact.kind == "macos_dmg") &&
                   (t.architecture == "arm64" || t.architecture == "x64");
    }
    if (!combo_ok) return fail("bad-request");

    if (out) *out = t;
    return true;
}

bool parse_update_task(const std::string& body, UpdateTask* out, std::string* error) {
    Json doc;
    if (!Json::parse(body, doc)) {
        if (error) *error = "bad-request";
        return false;
    }
    return parse_update_task(doc, out, error);
}

bool task_matches_local(const UpdateTask& task, const std::string& platform,
                        const std::string& architecture) {
    if (task.platform != platform) return false;
    if (task.architecture == architecture) return true;
    // amd64 与 x64 同义（Linux 侧写 amd64）
    const auto is_x64 = [](const std::string& a) { return a == "x64" || a == "amd64"; };
    return is_x64(task.architecture) && is_x64(architecture);
}

bool artifact_is_managed(const UpdateTask& task) {
    return is_managed_artifact_url(task.artifact.url);
}

bool artifact_uses_node_token(const UpdateTask& task) {
    return artifact_is_managed(task);
}

std::string resolve_artifact_url(const std::string& base_url, const UpdateTask& task) {
    if (task.artifact.url.empty()) return std::string();
    if (task.artifact.url[0] == '/') {
        std::string b = base_url;
        while (!b.empty() && b.back() == '/') b.pop_back();
        return b + task.artifact.url;
    }
    return task.artifact.url;
}

Json build_status_body(const std::string& state, const std::string& reason_code) {
    Json o = Json::object();
    o["state"] = Json(state);
    if (!reason_code.empty()) o["reason_code"] = Json(reason_code);
    return o;
}

bool validate_status_response(const std::string& body, const std::string& task_id,
                              const std::string& state, const std::string& reason_code,
                              std::string* error) {
    auto fail = [error](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    Json doc;
    if (!Json::parse(body, doc) || !doc.is_object()) return fail("bad-request");
    static const std::set<std::string> kKeys = {"task_id", "state", "reason_code"};
    if (has_extra_keys(doc, kKeys)) return fail("bad-request");
    const Json* tid = doc.find("task_id");
    const Json* st = doc.find("state");
    if (!tid || !tid->is_string() || !st || !st->is_string()) return fail("bad-request");
    if (rules::normalize_uuid(tid->as_string()) != rules::normalize_uuid(task_id)) {
        return fail("bad-request");
    }
    if (st->as_string() != state) return fail("bad-request");
    std::string resp_reason;
    if (const Json* rc = doc.find("reason_code"); rc && !rc->is_null()) {
        if (!rc->is_string()) return fail("bad-request");
        resp_reason = rc->as_string();
    }
    if (resp_reason != reason_code) return fail("bad-request");
    return true;
}

}  // namespace calldesk::updater
