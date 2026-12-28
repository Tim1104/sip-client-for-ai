// SPDX-License-Identifier: GPL-3.0-or-later
// M6 测试：更新任务协议（严格解析/组合校验/状态上报体与响应校验）与任务制更新引擎
// （accepted 确认→下载校验→drain→install→verify→提交/回滚、失败原因码、journal 恢复、终态去重）。
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "core/crypto.h"
#include "core/time_util.h"
#include "storage/database.h"
#include "telemetry/relay_service.h"
#include "updater/fs_update_platform.h"
#include "updater/update_engine.h"
#include "updater/update_journal.h"
#include "updater/update_protocol.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::updater;

namespace {

constexpr const char* kTaskId = "7c2f0a9e-5c1d-4c3b-9a1e-2f0b7d6e4c11";
constexpr const char* kArtifactBytes = "PKG!";
int g_tmp_seq = 0;

std::string make_tmp_dir(const std::string& tag) {
    ++g_tmp_seq;
    const auto p = std::filesystem::temp_directory_path() /
                   ("calldesk-upd-" + tag + "-" + std::to_string(g_tmp_seq));
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);
    return p.string();
}

Json make_task(const std::string& task_id, const std::string& platform,
               const std::string& arch, const std::string& kind, const std::string& url,
               int64_t size_bytes, const std::string& sha, const std::string& target_version,
               int64_t expires_ms) {
    Json t = Json::object();
    t["task_id"] = Json(task_id);
    t["target_version"] = Json(target_version);
    t["platform"] = Json(platform);
    t["architecture"] = Json(arch);
    t["expires_at"] = Json(iso8601_utc(expires_ms));
    Json a = Json::object();
    a["kind"] = Json(kind);
    if (kind == "docker_image") {
        a["image"] = Json("registry.example.com/team/app@sha256:" + sha);
    } else {
        a["url"] = Json(url);
        a["size_bytes"] = Json(size_bytes);
        a["sha256"] = Json(sha);
        if (kind == "docker_archive") a["image_id"] = Json("sha256:" + sha);
    }
    t["artifact"] = a;
    return t;
}

struct UpdFixture {
    std::string dir;
    Database unused_db;
    telemetry::MockRelayHttp http;
    FakeClock clock;
    MockUpdateHost host;
    MockUpdatePlatform platform;
    UpdateConfig cfg;
    std::unique_ptr<UpdateEngine> engine;

    // 服务端状态
    std::string task_body;  // 空 = 204
    int poll_status = 204;
    int status_http = 200;
    bool bad_status_response = false;
    std::vector<std::string> posted_states;
    std::vector<std::string> posted_reasons;
    std::vector<std::string> posted_task_ids;
    std::vector<std::string> status_auth_headers;
    std::string artifact_bytes = kArtifactBytes;

    explicit UpdFixture(const std::string& tag) {
        dir = make_tmp_dir(tag);
        cfg.base_url = "https://relay.example.com/api/v1/sip-relay";
        cfg.token = "sipn_secret_token";
        cfg.platform = "macos";
        cfg.architecture = "arm64";
        cfg.app_version = "1.0.0";
        cfg.artifact_dir = (std::filesystem::path(dir) / "artifacts").string();
        cfg.journal_path = (std::filesystem::path(dir) / "updater" / "journal.sqlite").string();
        cfg.poll_interval_sec = 300;
        cfg.drain_timeout_sec = 120;
        http.handler = [this](const std::string& method, const std::string& url,
                              const std::string& body) {
            telemetry::RelayHttpResponse r;
            if (method == "GET" && url.size() >= 8 &&
                url.compare(url.size() - 8, 8, "/updates") == 0) {
                r.status = poll_status;
                if (poll_status == 200) r.body = task_body;
                return r;
            }
            if (method == "GET" && url.size() >= 9 &&
                url.compare(url.size() - 9, 9, "/artifact") == 0) {
                r.status = artifact_http;
                if (artifact_http == 200) r.body = artifact_bytes;
                return r;
            }
            if (method == "POST" && url.find("/status") != std::string::npos) {
                Json req;
                Json::parse(body, req);
                const std::string st = req.at("state").str();
                const std::string rc = req.contains("reason_code") ? req.at("reason_code").str() : "";
                posted_states.push_back(st);
                posted_reasons.push_back(rc);
                // task id 从 URL 中提取
                const std::string prefix = "/updates/";
                const size_t a = url.find(prefix);
                const size_t b = url.find("/status", a);
                posted_task_ids.push_back(url.substr(a + prefix.size(), b - a - prefix.size()));
                if (status_http != 200) {
                    r.status = status_http;
                    return r;
                }
                Json resp = Json::object();
                resp["task_id"] = Json(posted_task_ids.back());
                resp["state"] = Json(bad_status_response ? std::string("succeeded") : st);
                if (!rc.empty()) resp["reason_code"] = Json(rc);
                r.status = 200;
                r.body = resp.dump();
                return r;
            }
            r.status = 404;
            return r;
        };
        engine = std::make_unique<UpdateEngine>(cfg, http, host, platform);
    }
    ~UpdFixture() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    void serve_task(const Json& task) {
        task_body = task.dump();
        poll_status = 200;
    }
    int count_states(const std::string& st) const {
        int n = 0;
        for (const auto& s : posted_states) {
            if (s == st) ++n;
        }
        return n;
    }
    int last_state_index(const std::string& st) const {
        for (int i = static_cast<int>(posted_states.size()) - 1; i >= 0; --i) {
            if (posted_states[i] == st) return i;
        }
        return -1;
    }

    int artifact_http = 200;
};

std::string sha_of(const std::string& s) { return sha256_hex(s); }

}  // namespace

TEST(update_protocol_task_validation) {
    const std::string sha = sha_of(kArtifactBytes);
    const int64_t exp = 1790000000000LL;
    // 合法 macOS 扩展任务（相对受管路径）
    {
        Json t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                           std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        UpdateTask out;
        std::string err;
        CHECK(parse_update_task(t.dump(), &out, &err));
        CHECK_EQ(out.task_id, std::string(kTaskId));
        CHECK_EQ(out.target_version, std::string("1.1.0"));
        CHECK_EQ(out.platform, std::string("macos"));
        CHECK_EQ(out.expires_at_ms, exp);
        CHECK_EQ(out.artifact.kind, std::string("macos_pkg"));
        CHECK(artifact_is_managed(out));
        CHECK(artifact_uses_node_token(out));
        CHECK_EQ(resolve_artifact_url("https://h/api/v1/sip-relay/", out),
                 std::string("https://h/api/v1/sip-relay/updates/") + kTaskId + "/artifact");
        // 本地匹配
        CHECK(task_matches_local(out, "macos", "arm64"));
        CHECK(!task_matches_local(out, "windows", "x64"));
        // 同义架构 x64/amd64
        CHECK(task_matches_local(out, "linux", "amd64") == false);
    }
    // 绝对 https 外部 URL：仅遗留 Windows 任务兼容，且不带节点令牌
    {
        Json t = make_task(kTaskId, "windows", "x64", "windows_zip",
                           "https://cdn.example.com/pkg/app.zip", 4, sha, "1.1.0", exp);
        UpdateTask out;
        CHECK(parse_update_task(t.dump(), &out, nullptr));
        CHECK(!artifact_is_managed(out));
        CHECK(!artifact_uses_node_token(out));
        CHECK_EQ(resolve_artifact_url("https://h/x", out), std::string("https://cdn.example.com/pkg/app.zip"));
        // 非 Windows 不允许外部 URL
        Json m = make_task(kTaskId, "macos", "arm64", "macos_dmg",
                           "https://cdn.example.com/pkg/app.dmg", 4, sha, "1.1.0", exp);
        CHECK(!parse_update_task(m.dump(), &out, nullptr));
    }
    // 额外字段一律拒绝
    {
        Json t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                           std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        t["extra"] = Json("x");
        UpdateTask out;
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
        t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                      std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        t["artifact"]["extra"] = Json(1);
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
    }
    // 组合关系：macos 只接受 arm64/x64 + pkg/dmg；windows 只 x64+zip
    {
        UpdateTask out;
        Json bad = make_task(kTaskId, "macos", "amd64", "macos_pkg",
                             std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        CHECK(!parse_update_task(bad.dump(), &out, nullptr));
        bad = make_task(kTaskId, "windows", "x64", "macos_pkg",
                        std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        CHECK(!parse_update_task(bad.dump(), &out, nullptr));
        bad = make_task(kTaskId, "windows", "arm64", "windows_zip",
                        std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        CHECK(!parse_update_task(bad.dump(), &out, nullptr));
        // linux + docker_source：必须受管 URL 且 ≤16 MiB
        bad = make_task(kTaskId, "linux", "amd64", "docker_source",
                        std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        CHECK(parse_update_task(bad.dump(), &out, nullptr));
        bad["artifact"]["url"] = Json("https://other.example.com/src.zip");
        CHECK(!parse_update_task(bad.dump(), &out, nullptr));
        bad["artifact"]["url"] = Json(std::string("/updates/") + kTaskId + "/artifact");
        bad["artifact"]["size_bytes"] = Json(static_cast<int64_t>(16LL * 1024 * 1024 + 1));
        CHECK(!parse_update_task(bad.dump(), &out, nullptr));
        // docker_image 仅平台侧登记：字段集合为 kind + image
        Json di = make_task(kTaskId, "linux", "amd64", "docker_image", "", 4, sha, "1.1.0", exp);
        UpdateTask o2;
        CHECK(parse_update_task(di.dump(), &o2, nullptr));
        CHECK_EQ(o2.artifact.image.rfind("registry.example.com/", 0), static_cast<size_t>(0));
    }
    // 字段取值
    {
        UpdateTask out;
        Json t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                           std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        t["target_version"] = Json(std::string(33, '1'));
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
        t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                      std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        t["artifact"]["sha256"] = Json(std::string(64, 'A'));
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
        t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                      std::string("/updates/") + kTaskId + "/artifact", 0, sha, "1.1.0", exp);
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
        t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                      "https://user:pw@cdn.example.com/a.pkg", 4, sha, "1.1.0", exp);
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
        t = make_task(kTaskId, "macos", "arm64", "macos_pkg",
                      std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0", exp);
        t["expires_at"] = Json("2026-12-26T02:00:00");  // 缺时区
        CHECK(!parse_update_task(t.dump(), &out, nullptr));
        CHECK(!parse_update_task(std::string("not json"), &out, nullptr));
        CHECK(!parse_update_task(Json::array(), &out, nullptr));
    }
    // ISO 时间解析（含时区偏移）
    {
        int64_t ms = 0;
        CHECK(parse_iso8601_utc("2026-12-26T02:00:00Z", &ms));
        CivilTime ct;
        ct.year = 2026;
        ct.month = 12;
        ct.day = 26;
        ct.hour = 2;
        ct.minute = 0;
        ct.second = 0;
        CHECK_EQ(ms, ms_from_civil_utc(ct));
        int64_t ms2 = 0;
        CHECK(parse_iso8601_utc("2026-12-26T10:00:00.500+08:00", &ms2));
        CHECK_EQ(ms2, ms + 500);
    }
    // reason_code 与状态
    CHECK(is_valid_reason_code("install_failed"));
    CHECK(is_valid_reason_code("a1_b-2"));
    CHECK(!is_valid_reason_code(""));
    CHECK(!is_valid_reason_code("Bad"));
    CHECK(!is_valid_reason_code(std::string(65, 'a')));
    CHECK(is_valid_reason_code("x"));
    CHECK(is_update_state("downloading"));
    CHECK(!is_update_state("prepared"));
    CHECK(is_terminal_state("succeeded"));
    CHECK(is_terminal_state("rolled_back"));
    CHECK(is_terminal_state("recovery_failed"));
    CHECK(is_terminal_state("failed"));
    CHECK(!is_terminal_state("accepted"));
    // 上报体与响应校验
    {
        const Json b = build_status_body("failed", "install_failed");
        CHECK_EQ(b.at("state").str(), std::string("failed"));
        CHECK_EQ(b.at("reason_code").str(), std::string("install_failed"));
        CHECK(!build_status_body("downloading", "").contains("reason_code"));
        std::string err;
        CHECK(validate_status_response(
            R"({"task_id":"7c2f0a9e-5c1d-4c3b-9a1e-2f0b7d6e4c11","state":"accepted"})",
            kTaskId, "accepted", "", &err));
        CHECK(validate_status_response(
            std::string(R"({"task_id":")") + kTaskId +
                R"(","state":"failed","reason_code":"install_failed"})",
            kTaskId, "failed", "install_failed", &err));
        CHECK(!validate_status_response(
            std::string(R"({"task_id":")") + kTaskId + R"(","state":"succeeded"})", kTaskId,
            "accepted", "", &err));
        CHECK(!validate_status_response(
            std::string(R"({"task_id":")") + kTaskId +
                R"(","state":"failed","reason_code":"other"})",
            kTaskId, "failed", "install_failed", &err));
        CHECK(!validate_status_response(
            R"({"task_id":"00000000-0000-4000-8000-000000000000","state":"accepted"})",
            kTaskId, "accepted", "", &err));
        CHECK(!validate_status_response(R"({"task_id":"x","state":"accepted","extra":1})",
                                        kTaskId, "accepted", "", &err));
        CHECK(!validate_status_response("oops", kTaskId, "accepted", "", &err));
    }
}

TEST(update_engine_happy_path) {
    UpdFixture f("happy");
    const int64_t now = f.clock.now_ms();
    CHECK(f.engine->initialize(now));
    // 基线稳定身份
    CHECK_EQ(f.engine->stats(now).state, std::string(""));
    const std::string sha = sha_of(kArtifactBytes);
    f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                           std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                           now + 3600000));
    f.engine->tick(now);
    // 状态上报顺序：accepted 必须先确认，随后 downloading → draining → installing → verifying → succeeded
    CHECK_EQ(static_cast<int>(f.posted_states.size()), 6);
    if (f.posted_states.size() == 6) {
        CHECK_EQ(f.posted_states[0], std::string("accepted"));
        CHECK_EQ(f.posted_states[1], std::string("downloading"));
        CHECK_EQ(f.posted_states[2], std::string("draining"));
        CHECK_EQ(f.posted_states[3], std::string("installing"));
        CHECK_EQ(f.posted_states[4], std::string("verifying"));
        CHECK_EQ(f.posted_states[5], std::string("succeeded"));
    }
    for (const auto& id : f.posted_task_ids) CHECK_EQ(id, std::string(kTaskId));
    CHECK_EQ(f.platform.prepare_calls, 1);
    CHECK_EQ(f.platform.install_calls, 1);
    CHECK_EQ(f.platform.verify_calls, 1);
    CHECK_EQ(f.platform.restore_calls, 0);
    CHECK_EQ(f.host.pause_calls, 1);
    CHECK_EQ(f.host.resume_calls, 1);
    CHECK(f.host.accepting);
    // 校验 artifact 落盘与大小
    CHECK(f.platform.last_artifact_path.find(kTaskId) != std::string::npos);
    {
        std::ifstream ifs(f.platform.last_artifact_path, std::ios::binary);
        std::string got((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        CHECK_EQ(got, std::string(kArtifactBytes));
    }
    // 终态已确认：无待发上报；稳定身份更新为候选；活动任务结束
    UpdateStats st = f.engine->stats(now);
    CHECK_EQ(st.state, std::string(""));
    CHECK_EQ(st.pending_reports, 0);
    CHECK_EQ(st.last_error, std::string(""));
    CHECK_EQ(st.next_poll_at_ms, now + 300000);
    CHECK_EQ(f.platform.running.find("candidate-" + std::string(kTaskId)) != std::string::npos, true);
    // 找到 succeeded 带无 reason
    CHECK_EQ(f.last_state_index("succeeded"), 5);
    CHECK_EQ(f.posted_reasons[5], std::string(""));
    // 下一轮轮询前不重复请求
    const int before = static_cast<int>(f.http.requests.size());
    f.engine->tick(now + 1000);
    CHECK_EQ(static_cast<int>(f.http.requests.size()), before);
}

TEST(update_engine_poll_no_task_expired_and_accept_retry) {
    UpdFixture f("poll");
    const int64_t now = f.clock.now_ms();
    CHECK(f.engine->initialize(now));
    // 204 无任务 → 已是最新
    f.poll_status = 204;
    f.engine->tick(now);
    UpdateStats st = f.engine->stats(now);
    CHECK(st.last_check_no_task);
    CHECK(st.last_error.empty());
    CHECK_EQ(st.next_poll_at_ms, now + 300000);
    CHECK(f.posted_states.empty());

    // 过期任务：不受理、不执行、不上报
    const std::string sha = sha_of(kArtifactBytes);
    const int64_t t1 = now + 300000;
    f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                           std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                           t1 - 1));
    f.engine->tick(t1);
    st = f.engine->stats(t1);
    CHECK_EQ(st.last_error, std::string("task-expired"));
    CHECK(st.state.empty());
    CHECK(f.posted_states.empty());
    CHECK_EQ(f.platform.prepare_calls, 0);

    // accepted 上报失败：不得开始执行；重试确认后再执行
    f.status_http = 500;
    const int64_t t2 = t1 + 300000;
    f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                           std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                           t2 + 3600000));
    f.engine->tick(t2);
    st = f.engine->stats(t2);
    CHECK_EQ(st.state, std::string("claiming"));
    CHECK(st.has_pending_report);
    CHECK_EQ(st.last_error, std::string("http-5xx"));
    CHECK_EQ(f.platform.prepare_calls, 0);
    CHECK_EQ(f.platform.install_calls, 0);
    // 平台响应不匹配（state 不一致）→ bad-request，仍不执行
    f.status_http = 200;
    f.bad_status_response = true;
    f.engine->tick(t2 + 1000);
    st = f.engine->stats(t2 + 1000);
    CHECK_EQ(st.last_error, std::string("bad-request"));
    CHECK_EQ(f.platform.install_calls, 0);
    // 恢复正确响应 → 补发 accepted 并执行到 succeeded
    f.bad_status_response = false;
    f.engine->tick(t2 + 2000);
    st = f.engine->stats(t2 + 2000);
    CHECK_EQ(st.state, std::string(""));
    CHECK_EQ(st.pending_reports, 0);
    CHECK_EQ(f.platform.install_calls, 1);
    CHECK_EQ(f.count_states("accepted") >= 3, true);  // 多次重试 accepted 直到确认
    CHECK_EQ(f.count_states("succeeded"), 1);
}

TEST(update_engine_failures_rollback_and_terminal_dedup) {
    // 安装失败 → rolling_back → rolled_back，稳定身份不变
    {
        UpdFixture f("install-fail");
        const int64_t now = f.clock.now_ms();
        CHECK(f.engine->initialize(now));
        f.platform.fail_install = true;
        const std::string sha = sha_of(kArtifactBytes);
        f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                               std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                               now + 3600000));
        f.engine->tick(now);
        CHECK_EQ(f.posted_states.size(), static_cast<size_t>(6));
        if (f.posted_states.size() == 6) {
            CHECK_EQ(f.posted_states[4], std::string("rolling_back"));
            CHECK_EQ(f.posted_states[5], std::string("rolled_back"));
            CHECK_EQ(f.posted_reasons[4], std::string("install_failed"));
            CHECK_EQ(f.posted_reasons[5], std::string("install_failed"));
        }
        CHECK_EQ(f.platform.restore_calls, 1);
        CHECK_EQ(f.platform.running, std::string(R"({"version":"1.0.0","identity":"install-0"})"));
        CHECK(f.host.accepting);
        // 终态任务再次投递不会重装
        const int prepares = f.platform.prepare_calls;
        f.engine->tick(now + 300001);
        CHECK_EQ(f.platform.prepare_calls, prepares);
        CHECK(f.engine->stats(now).last_error == "duplicate-task");
        CHECK(f.platform.running == std::string(R"({"version":"1.0.0","identity":"install-0"})"));
    }
    // 验证失败 + 恢复失败 → recovery_failed（阻断后续任务，不再自动切换）
    {
        UpdFixture f("recovery-fail");
        const int64_t now = f.clock.now_ms();
        CHECK(f.engine->initialize(now));
        f.platform.fail_verify = true;
        f.platform.fail_restore = true;
        const std::string sha = sha_of(kArtifactBytes);
        f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                               std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                               now + 3600000));
        f.engine->tick(now);
        UpdateStats st = f.engine->stats(now);
        CHECK_EQ(st.state, std::string("recovery_failed"));
        CHECK_EQ(st.last_reason, std::string("restore_failed"));
        CHECK_EQ(st.pending_reports, 0);
        CHECK_EQ(f.posted_states.size(), static_cast<size_t>(7));
        if (f.posted_states.size() == 7) {
            CHECK_EQ(f.posted_states[4], std::string("verifying"));
            CHECK_EQ(f.posted_states[5], std::string("rolling_back"));
            CHECK_EQ(f.posted_states[6], std::string("recovery_failed"));
            CHECK_EQ(f.posted_reasons[5], std::string("verify_failed"));
            CHECK_EQ(f.posted_reasons[6], std::string("restore_failed"));
        }
        // 阻断：即使轮询时间到也不再请求新任务
        const int before = static_cast<int>(f.http.count("GET", "/updates"));
        f.engine->set_poll_interval_sec(1);
        f.engine->tick(now + 100000);
        CHECK_EQ(f.http.count("GET", "/updates"), before);
        CHECK(f.platform.running.find("candidate-") != std::string::npos);
    }
    // 校验失败：size 不符 / sha 不符 → failed（不进入 draining/install）
    {
        UpdFixture f("checksum");
        const int64_t now = f.clock.now_ms();
        CHECK(f.engine->initialize(now));
        const std::string sha = sha_of(kArtifactBytes);
        f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                               std::string("/updates/") + kTaskId + "/artifact", 5, sha, "1.1.0",
                               now + 3600000));
        f.engine->tick(now);
        UpdateStats st = f.engine->stats(now);
        CHECK(st.state.empty());
        CHECK_EQ(st.last_reason, std::string("size_mismatch"));
        CHECK_EQ(f.platform.prepare_calls, 0);
        CHECK_EQ(f.host.pause_calls, 0);
        CHECK(f.posted_states.back() == "failed");
        CHECK(f.posted_reasons.back() == "size_mismatch");
        // 平台不匹配（任务 platform=windows 但本机 macOS）
        const std::string tid2 = "7c2f0a9e-5c1d-4c3b-9a1e-2f0b7d6e4c12";
        f.serve_task(make_task(tid2, "windows", "x64", "windows_zip",
                               "https://cdn.example.com/a.zip", 4, sha, "1.1.0", now + 3600000));
        f.engine->tick(now + 300001);
        CHECK(f.engine->stats(now).last_reason == "platform_mismatch");
        CHECK(f.posted_task_ids.back() == tid2);
        CHECK(f.posted_reasons.back() == "platform_mismatch");
        CHECK_EQ(f.platform.prepare_calls, 0);
    }
}

TEST(update_engine_drain_wait_timeout_and_recovery) {
    // drain 等待在途通话结束
    {
        UpdFixture f("drain");
        const int64_t now = f.clock.now_ms();
        CHECK(f.engine->initialize(now));
        f.host.active = 1;
        const std::string sha = sha_of(kArtifactBytes);
        f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                               std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                               now + 3600000));
        f.engine->tick(now);
        UpdateStats st = f.engine->stats(now);
        CHECK_EQ(st.state, std::string("draining"));
        CHECK(!f.host.accepting);
        CHECK_EQ(f.platform.install_calls, 0);
        CHECK_EQ(f.platform.prepare_calls, 1);
        // 仍在通话：保持 draining
        f.engine->tick(now + 5000);
        CHECK_EQ(f.engine->stats(now).state, std::string("draining"));
        CHECK_EQ(f.platform.install_calls, 0);
        // 通话结束 → 继续安装并提交
        f.host.active = 0;
        f.engine->tick(now + 6000);
        st = f.engine->stats(now + 6000);
        CHECK_EQ(st.state, std::string(""));
        CHECK_EQ(f.platform.install_calls, 1);
        CHECK_EQ(f.posted_states.back(), std::string("succeeded"));
        CHECK(f.platform.running.find("candidate-") != std::string::npos);
    }
    // drain 超时 → 自动恢复接听并 failed(drain_timeout)
    {
        UpdFixture f("drain-timeout");
        f.cfg.drain_timeout_sec = 10;
        f.engine = std::make_unique<UpdateEngine>(f.cfg, f.http, f.host, f.platform);
        const int64_t now = f.clock.now_ms();
        CHECK(f.engine->initialize(now));
        f.host.active = 2;
        const std::string sha = sha_of(kArtifactBytes);
        f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                               std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                               now + 3600000));
        f.engine->tick(now);
        CHECK_EQ(f.engine->stats(now).state, std::string("draining"));
        f.engine->tick(now + 9000);
        CHECK_EQ(f.engine->stats(now).state, std::string("draining"));
        f.engine->tick(now + 11000);
        UpdateStats st = f.engine->stats(now + 11000);
        CHECK(st.state.empty());
        CHECK_EQ(st.last_reason, std::string("drain_timeout"));
        CHECK(f.host.accepting);
        CHECK_EQ(f.platform.install_calls, 0);
        CHECK_EQ(f.posted_states.back(), std::string("failed"));
        CHECK_EQ(f.posted_reasons.back(), std::string("drain_timeout"));
    }
    // 重启恢复：draining 状态 → 恢复接听并 failed(updater_restarted)，补发终态报告
    {
        UpdFixture f("recover-drain");
        const int64_t now = f.clock.now_ms();
        CHECK(f.engine->initialize(now));
        f.host.active = 1;
        const std::string sha = sha_of(kArtifactBytes);
        f.serve_task(make_task(kTaskId, "macos", "arm64", "macos_pkg",
                               std::string("/updates/") + kTaskId + "/artifact", 4, sha, "1.1.0",
                               now + 3600000));
        f.engine->tick(now);
        CHECK_EQ(f.engine->stats(now).state, std::string("draining"));
        // 模拟崩溃重启：新引擎共用 journal，离线（先让上报失败）初始化恢复
        f.status_http = 500;
        MockUpdateHost host2;
        MockUpdatePlatform plat2;
        UpdateEngine e2(f.cfg, f.http, host2, plat2);
        const int before_reports = static_cast<int>(f.posted_states.size());
        CHECK(e2.initialize(now + 1000));
        UpdateStats st = e2.stats(now + 1000);
        CHECK_EQ(st.state, std::string(""));
        CHECK_EQ(st.pending_reports, 1);
        CHECK_EQ(st.last_reason, std::string("updater_restarted"));
        CHECK(host2.resume_calls >= 1);
        CHECK_EQ(plat2.install_calls, 0);
        // 补发 failed 报告
        f.status_http = 200;
        e2.tick(now + 2000);
        CHECK(static_cast<int>(f.posted_states.size()) == before_reports + 1);
        CHECK_EQ(f.posted_states.back(), std::string("failed"));
        CHECK_EQ(f.posted_reasons.back(), std::string("updater_restarted"));
        CHECK_EQ(e2.stats(now + 2000).pending_reports, 0);
    }
    // 重启恢复：installing/verifying 已切换 → 回滚上一版本
    {
        std::string dir = make_tmp_dir("recover-install");
        const std::string jp = (std::filesystem::path(dir) / "journal.sqlite").string();
        const std::string prev = R"({"version":"1.0.0","identity":"install-0"})";
        const std::string cand = R"({"version":"1.1.0","identity":"candidate-xyz"})";
        {
            UpdateJournal j;
            CHECK(j.open(jp));
            j.claim(kTaskId, make_task(kTaskId, "macos", "arm64", "macos_pkg",
                                       std::string("/updates/") + kTaskId + "/artifact", 4,
                                       sha_of(kArtifactBytes), "1.1.0", 1)
                               .dump(),
                    100);
            j.mark_accepted(kTaskId, 100);
            j.transition(kTaskId, "installing", "", "", "", 100, prev, cand);
        }
        telemetry::MockRelayHttp http;
        FakeClock clock;
        MockUpdateHost host;
        MockUpdatePlatform plat;
        plat.running = cand;  // 模拟已切换
        UpdateConfig cfg;
        cfg.base_url = "https://relay.example.com/api/v1/sip-relay";
        cfg.token = "tok";
        cfg.artifact_dir = (std::filesystem::path(dir) / "a").string();
        cfg.journal_path = jp;
        const int64_t now = clock.now_ms();
        http.handler = [&](const std::string& method, const std::string& url,
                           const std::string& body) {
            telemetry::RelayHttpResponse r;
            if (method == "POST" && url.find("/status") != std::string::npos) {
                Json req;
                Json::parse(body, req);
                Json resp = Json::object();
                resp["task_id"] = Json(kTaskId);
                resp["state"] = req.at("state");
                if (req.contains("reason_code")) resp["reason_code"] = req.at("reason_code");
                r.status = 200;
                r.body = resp.dump();
                return r;
            }
            r.status = 204;
            return r;
        };
        UpdateEngine e(cfg, http, host, plat);
        CHECK(e.initialize(now));
        // 恢复流程：rolling_back → restore → rolled_back，并已补发报告
        CHECK_EQ(plat.restore_calls, 1);
        CHECK_EQ(plat.running, prev);
        UpdateStats st = e.stats(now);
        CHECK_EQ(st.state, std::string(""));
        CHECK_EQ(st.last_reason, std::string("updater_restarted"));
        CHECK_EQ(st.pending_reports, 0);
        CHECK_EQ(http.count("POST", "/status"), 2);  // rolling_back + rolled_back
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
}

TEST(filesystem_update_platform_lifecycle) {
    const std::string base = make_tmp_dir("fsplat");
    const std::string install_root = (std::filesystem::path(base) / "app").string();
    std::error_code ec;
    std::filesystem::create_directories(install_root, ec);
    {
        std::ofstream ofs((std::filesystem::path(install_root) / "calldesk.bin").string());
        ofs << "v1.0.0";
    }
    {
        std::ofstream ofs((std::filesystem::path(install_root) / ".calldesk-version").string());
        ofs << "1.0.0\n";
    }

    FilesystemUpdatePlatform plat(install_root);
    CHECK_EQ(plat.install_root(), install_root);

    // current_release 应能读出版本 1.0.0
    std::string cur = plat.current_release();
    CHECK(cur.find("1.0.0") != std::string::npos);

    // 准备 artifact（模拟下载的包）
    const std::string artifact = (std::filesystem::path(base) / "pkg.zip").string();
    {
        std::ofstream ofs(artifact, std::ios::binary);
        ofs << "NEWPKG-1.1.0-CONTENT";
    }
    UpdateTask task;
    task.task_id = "t-1";
    task.target_version = "1.1.0";
    std::string candidate, fail;
    CHECK(plat.prepare(task, artifact, &candidate, &fail));
    CHECK(fail.empty());
    CHECK(candidate.find("1.1.0") != std::string::npos);
    CHECK(std::filesystem::exists(plat.staging_dir(), ec));

    // install：替换 install_root
    CHECK(plat.install(task, candidate, &fail));
    CHECK(fail.empty());
    CHECK(std::filesystem::exists(plat.backup_dir(), ec));
    // 版本标记已更新为 1.1.0
    std::string v;
    CHECK(plat.verify(task, candidate, &fail));
    CHECK(fail.empty());
    // restore 回滚到 1.0.0
    const std::string prev = plat.current_release();
    CHECK(plat.restore(prev, &fail));
    CHECK(fail.empty());
    std::string restored;
    std::ifstream ifs((std::filesystem::path(install_root) / ".calldesk-version").string());
    std::getline(ifs, restored);
    CHECK_EQ(restored, std::string("1.0.0"));

    std::filesystem::remove_all(base, ec);
}

TEST(filesystem_update_platform_errors) {
    const std::string base = make_tmp_dir("fsplat-err");
    std::error_code ec;
    std::filesystem::create_directories(base, ec);
    FilesystemUpdatePlatform plat((std::filesystem::path(base) / "app").string());

    // 空 install_root（直接用空串构造）
    FilesystemUpdatePlatform empty("");
    std::string candidate, fail;
    UpdateTask task;
    task.task_id = "t";
    task.target_version = "1.1.0";
    CHECK(!empty.prepare(task, "whatever", &candidate, &fail));
    CHECK(!fail.empty());

    // artifact 不存在
    CHECK(!plat.prepare(task, (std::filesystem::path(base) / "nope.zip").string(), &candidate, &fail));
    CHECK(!fail.empty());

    // 空 artifact
    const std::string empty_artifact = (std::filesystem::path(base) / "empty.zip").string();
    { std::ofstream ofs(empty_artifact); }
    CHECK(!plat.prepare(task, empty_artifact, &candidate, &fail));
    CHECK(!fail.empty());

    // 非法 candidate 身份
    CHECK(!plat.install(task, "not-json", &fail));
    CHECK(!fail.empty());
    CHECK(!plat.verify(task, "not-json", &fail));
    CHECK(!plat.restore("not-json", &fail));

    std::filesystem::remove_all(base, ec);
}
