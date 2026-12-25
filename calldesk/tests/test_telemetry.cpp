// SPDX-License-Identifier: GPL-3.0-or-later
// M6 测试：遥测协议（退避/抖动/心跳体/事件体/call.record payload/deployment.state 哈希/manifest 19+3 键校验）
// 与 RelayService（心跳→manifest 拉取/应用/拒绝/离线恢复、outbox 投递、429/401/503/400 处理、保留期与驱逐）
#include <memory>
#include <string>
#include <vector>

#include "core/crypto.h"
#include "core/time_util.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"
#include "telemetry/relay_service.h"
#include "telemetry/telemetry_protocol.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::telemetry;

namespace {

constexpr const char* kLocalAgent = "11111111-2222-4333-8444-555555555555";

Json sample_manifest(int version = 15) {
    Json doc;
    doc = Json::object();
    doc["version"] = Json(version);
    Json s = Json::object();
    s["pipecat_agent_id"] = Json("AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE");
    s["business_hours_start"] = Json("09:00");
    s["business_hours_end"] = Json("18:00");
    s["business_timezone"] = Json("Asia/Shanghai");
    s["transfer_extension"] = Json("8010");
    s["transfer_method"] = Json("refer");
    s["transfer_on_hold"] = Json(false);
    s["allow_dynamic_transfer_target"] = Json(true);
    s["enable_wakeup_transfer"] = Json(true);
    s["transfer_allowed_extensions"] = Json("8000-8999");
    s["transfer_blocked_extensions"] = Json();
    s["transfer_extension_min_length"] = Json(3);
    s["transfer_extension_max_length"] = Json(6);
    s["transfer_failover_extensions"] = Json("1806,1006");
    s["transfer_failover_timeout"] = Json(20);
    s["max_concurrent_calls"] = Json(4);
    s["busy_redirect_extension"] = Json();
    s["wakeup_transfer_extension"] = Json("8005");
    s["max_call_duration"] = Json(600);
    doc["settings"] = s;
    Json r = Json::object();
    r["heartbeat_interval_seconds"] = Json(20);
    r["report_interval_seconds"] = Json(120);
    r["report_enabled"] = Json(false);
    doc["relay"] = r;
    return doc;
}

struct RelayFixture {
    Database db;
    SettingsStore settings{db};
    MemoryKeychain kc;
    MockRelayHttp http;
    FakeClock clock;
    std::unique_ptr<RelayService> svc;
    std::string manifest_body;
    int heartbeat_status = 200;
    int manifest_version = 15;
    int events_status = 200;
    std::string events_retry_after;
    std::string heartbeat_retry_after;
    int events_handler_mode = 0;  // 0 = 全部 accepted；1 = 第一 accepted 第二 duplicate 第三 rejected
    std::string events_last_body;

    RelayFixture() {
        db.open(":memory:");
        db.migrate();
        settings.load();
        settings.set("telemetry.enabled", Json(true));
        settings.set("telemetry.relay_base_url",
                     Json(std::string("https://relay.example.com/api/v1/sip-relay")));
        kc.set("relay.node_token", "sipn_secret_token");
        manifest_body = sample_manifest(15).dump();
        http.handler = [this](const std::string&, const std::string& url,
                              const std::string& body) {
            RelayHttpResponse r;
            if (url.find("/heartbeat") != std::string::npos) {
                r.status = heartbeat_status;
                if (heartbeat_status == 200) {
                    Json j = Json::object();
                    j["manifest_version"] = Json(manifest_version);
                    r.body = j.dump();
                } else {
                    r.retry_after = heartbeat_retry_after;
                }
                return r;
            }
            if (url.find("/manifest") != std::string::npos) {
                r.status = 200;
                r.body = manifest_body;
                return r;
            }
            if (url.find("/events") != std::string::npos) {
                events_last_body = body;
                r.status = events_status;
                r.retry_after = events_retry_after;
                if (events_status != 200) return r;
                Json resp = Json::object();
                Json results = Json::array();
                Json req;
                Json::parse(body, req);
                int idx = 0;
                for (const Json& e : req.at("events").items()) {
                    Json item = Json::object();
                    item["event_id"] = e.at("event_id");
                    if (events_handler_mode == 1 && idx == 1) {
                        item["outcome"] = Json("duplicate");
                    } else if (events_handler_mode == 1 && idx == 2) {
                        item["outcome"] = Json("rejected");
                        item["reason"] = Json("invalid-payload");
                    } else {
                        item["outcome"] = Json("accepted");
                    }
                    results.push_back(item);
                    ++idx;
                }
                resp["results"] = results;
                r.body = resp.dump();
                return r;
            }
            r.status = 404;
            return r;
        };
        svc = std::make_unique<RelayService>(db, settings, kc, http, clock, runtime());
        svc->set_jitter_rand01(0.5);  // 抖动取中位（±20% 下等于基准值），便于确定性断言
    }

    static RelayRuntimeInfo runtime() {
        RelayRuntimeInfo rt;
        rt.app_version = "1.0.0";
        rt.platform = "darwin";
        rt.arch = "arm64";
        rt.runtime_release = "1.1.0";
        rt.runtime_revision = "abc123";
        return rt;
    }

    CallRecord record(const std::string& id, const std::string& number, int64_t started) {
        CallRecord r;
        r.id = id;
        r.call_id = "sip-call-" + id;
        r.direction = "in";
        r.number = number;
        r.caller_kind = "room_number";
        r.called = "8001";
        r.result = "ai_done";
        r.duration_sec = 42;
        r.ring_sec = 3;
        r.started_at = started;
        r.ended_at = started + 45000;
        r.outcome = "completed";
        r.end_reason = "caller_hangup";
        r.sip_final_status = 200;
        r.tool_calls_json = R"({"transfer_to_human":1})";
        r.transfer_requested = true;
        r.transfer_trigger = "human";
        r.transfer_result = "failed";
        r.transfer_attempts = 1;
        r.transfer_method = "refer";
        r.codec = "PCMA";
        r.rx_packets = 100;
        r.tx_packets = 110;
        r.rx_lost = 2;
        r.jitter_ms = 1.5;
        return r;
    }
};

}  // namespace

TEST(telemetry_backoff_jitter_and_urls) {
    CHECK_EQ(backoff_seconds(0), 0);
    CHECK_EQ(backoff_seconds(1), 5);
    CHECK_EQ(backoff_seconds(2), 10);
    CHECK_EQ(backoff_seconds(3), 20);
    CHECK_EQ(backoff_seconds(6), 160);
    CHECK_EQ(backoff_seconds(7), 300);
    CHECK_EQ(backoff_seconds(20), 300);
    // 抖动边界：±20%
    CHECK_EQ(apply_jitter_ms(30000, 0.2, 0.0), 24000);
    CHECK_EQ(apply_jitter_ms(30000, 0.2, 0.5), 30000);
    CHECK_EQ(apply_jitter_ms(30000, 0.2, 1.0), 36000);
    CHECK_EQ(apply_jitter_ms(2000, 0.2, 0.0), 1600);
    CHECK_EQ(apply_jitter_ms(500, 0.2, 0.5), 1000);  // 下限 1 s
    // 心跳等待：无失败取间隔；失败取 max(interval, backoff)
    CHECK_EQ(heartbeat_wait_ms(30, 0, 0.2, 0.5), 30000);
    CHECK_EQ(heartbeat_wait_ms(30, 3, 0.2, 0.5), 30000);   // backoff 20 s < 30 s
    CHECK_EQ(heartbeat_wait_ms(30, 7, 0.2, 0.5), 300000);  // backoff 300 s
    CHECK_EQ(heartbeat_wait_ms(10, 2, 0.2, 0.5), 10000);
    // 事件等待：满批 1 s；退避
    CHECK_EQ(events_wait_ms(60, 0, false, 0.2, 0.5), 60000);
    CHECK_EQ(events_wait_ms(60, 0, true, 0.2, 0.5), 1000);
    CHECK_EQ(events_wait_ms(60, 4, false, 0.2, 0.5), 40000);  // 失败：backoff(4)=40 s
    CHECK_EQ(events_wait_ms(10, 5, false, 0.2, 0.5), 80000);  // backoff 80 s > 10 s
    // URL 拼接
    CHECK_EQ(join_relay_url("https://h/api/v1/sip-relay", "/heartbeat"),
             std::string("https://h/api/v1/sip-relay/heartbeat"));
    CHECK_EQ(join_relay_url("https://h/api/v1/sip-relay/", "manifest"),
             std::string("https://h/api/v1/sip-relay/manifest"));
}

TEST(telemetry_heartbeat_events_and_responses) {
    HeartbeatInput in;
    in.instance_id = "6f1c9a52-0d0e-4a1e-9d3f-2b7c8e5a1f44";
    in.sent_at_ms = 1766628000000LL;
    in.started_at_ms = 1766626800000LL;
    in.app_version = "1.0.0";
    in.platform = "linux";
    in.arch = "arm64";
    in.runtime_release = "1.1.0";
    in.runtime_revision = "rev1";
    in.sip_registered = true;
    in.outbox_pending = 3;
    in.oldest_pending_age_s = 12.5;
    in.last_error = "network";
    in.dropped = 2;
    in.applied_version = 14;
    in.manifest_error = "invalid-value:x";
    const Json hb = build_heartbeat_body(in);
    CHECK_EQ(hb.at("instance_id").str(), in.instance_id);
    CHECK_EQ(hb.at("sent_at").str(), iso8601_utc(1766628000000LL));
    CHECK_EQ(hb.at("runtime").at("platform").str(), std::string("linux"));
    CHECK_EQ(hb.at("runtime").at("arch").str(), std::string("arm64"));
    CHECK_EQ(hb.at("runtime").at("architecture").str(), std::string("arm64"));
    CHECK_EQ(hb.at("runtime").at("release_identity").str(), std::string("calldesk/1.1.0+rev1"));
    // macOS：真实 relay 只接受 linux/windows，runtime 上报 null（参考实现 runtime_identity 语义）
    {
        HeartbeatInput mac = in;
        mac.platform = "darwin";
        CHECK(build_heartbeat_body(mac).at("runtime").is_null());
    }
    CHECK_EQ(hb.at("sip").at("registered").as_bool(true), true);
    CHECK_EQ(hb.at("outbox").at("pending").as_int(), 3);
    CHECK_EQ(hb.at("outbox").at("last_error").str(), std::string("network"));
    CHECK(hb.at("outbox").at("last_success_at").is_null());
    CHECK_EQ(hb.at("manifest").at("applied_version").as_int(), 14);
    CHECK(hb.at("manifest").at("rejected_version").is_null());
    CHECK_EQ(hb.at("manifest").at("error").str(), std::string("invalid-value:x"));
    CHECK_EQ(hb.at("relay").at("heartbeat_interval_seconds").as_int(), 30);
    // outbox 读失败 → null
    HeartbeatInput bad = in;
    bad.outbox_available = false;
    CHECK(build_heartbeat_body(bad).at("outbox").is_null());

    // 心跳响应
    int mv = -99;
    CHECK(parse_heartbeat_response(R"({"manifest_version":15})", &mv));
    CHECK_EQ(mv, 15);
    CHECK(parse_heartbeat_response(R"({})", &mv));
    CHECK_EQ(mv, -1);
    CHECK(parse_heartbeat_response(R"({"manifest_version":null})", &mv));
    CHECK_EQ(mv, -1);
    CHECK(!parse_heartbeat_response(R"({"manifest_version":"15"})", &mv));
    CHECK(!parse_heartbeat_response("not json", &mv));

    // 事件体与响应
    OutboxEvent e1;
    e1.event_id = "evt-1";
    e1.type = "call.record";
    e1.occurred_at_ms = 1766628000000LL;
    e1.payload = Json::object();
    e1.payload["call_id"] = Json("c-12345678");
    const Json eb = build_events_body(in.instance_id, {e1});
    CHECK_EQ(eb.at("events").size(), static_cast<size_t>(1));
    CHECK_EQ(eb.at("events").items()[0].at("type").str(), std::string("call.record"));
    CHECK_EQ(eb.at("events").items()[0].at("occurred_at").str(), iso8601_utc(1766628000000LL));

    std::map<std::string, EventOutcome> out;
    CHECK(parse_events_response(
        R"({"results":[{"event_id":"a","outcome":"accepted"},{"event_id":"b","outcome":"rejected","reason":"unsupported-type"}]})",
        out));
    CHECK_EQ(out.size(), static_cast<size_t>(2));
    CHECK_EQ(out["b"].outcome, std::string("rejected"));
    CHECK_EQ(out["b"].reason, std::string("unsupported-type"));
    CHECK(!parse_events_response(R"({"results":[{"event_id":"a","outcome":"weird"}]})", out));
    CHECK(!parse_events_response(R"({"nope":[]})", out));
    CHECK(!parse_events_response("oops", out));
}

TEST(telemetry_call_record_and_deployment_payload) {
    RelayFixture f;
    const int64_t t0 = 1766628000000LL;
    CallRecord r = f.record("c-9f3a2e71", "13800135621", t0);
    r.in_business_hours = 1;
    r.config_version = 15;
    r.backend_connect_ms = 800;
    r.first_audio_ms = 1200;
    r.user_turns = 3;
    r.ai_responses = 3;
    r.interruptions = 1;
    const Json p = build_call_record_payload(r, "4DD560C2-DACB-4F62-9009-545EA2E63984");
    CHECK_EQ(p.at("call_id").str(), stable_call_uuid("c-9f3a2e71"));
    CHECK_EQ(p.at("call_id").str().size(), static_cast<size_t>(36));
    CHECK_EQ(stable_call_uuid("c-9f3a2e71"), stable_call_uuid("c-9f3a2e71"));
    CHECK(stable_call_uuid("c-9f3a2e71") != stable_call_uuid("c-9f3a2e72"));
    CHECK_EQ(stable_call_uuid("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"),
             std::string("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
    CHECK_EQ(p.at("agent_id").str(), std::string("4dd560c2-dacb-4f62-9009-545ea2e63984"));
    CHECK_EQ(p.at("caller").str(), std::string("13800135621"));
    CHECK_EQ(p.at("caller_kind").str(), std::string("room_number"));
    CHECK_EQ(p.at("outcome").str(), std::string("completed"));
    CHECK_EQ(p.at("end_reason").str(), std::string("caller_hangup"));
    CHECK_EQ(p.at("invited_at").str(), iso8601_utc(t0));
    CHECK_EQ(p.at("answered_at").str(), iso8601_utc(t0 + 3000));
    CHECK_EQ(p.at("ended_at").str(), iso8601_utc(t0 + 45000));
    CHECK_EQ(p.at("setup_ms").as_int(), 3000);
    CHECK_EQ(p.at("talk_s").as_int(), 42);
    CHECK_EQ(p.at("duration_s").as_int(), 45);
    CHECK_EQ(p.at("in_business_hours").as_bool(), true);
    CHECK_EQ(p.at("config_version").as_int(), 15);
    CHECK_EQ(p.at("tool_calls").at("transfer_to_human").as_int(), 1);
    CHECK_EQ(p.at("transfer").at("trigger").str(), std::string("human"));
    CHECK_EQ(p.at("transfer").at("attempts").as_int(), 1);
    CHECK_EQ(p.at("media").at("codec").str(), std::string("PCMA"));
    CHECK_EQ(p.at("media").at("rx_lost").as_int(), 2);
    // 明确不包含：转写/音频/异常消息等
    CHECK(!p.contains("transcript"));
    CHECK(!p.contains("summary"));
    CHECK(!p.contains("audio"));
    // 未接来电：answered_at / ended_at / setup_ms 为 null
    CallRecord missed = f.record("c-00000001", "13800135621", t0);
    missed.outcome = "rejected";
    missed.result = "missed";
    missed.duration_sec = 0;
    missed.ended_at = 0;
    missed.ring_sec = 30;
    missed.end_reason.clear();
    missed.caller_kind = "external";
    const Json mp = build_call_record_payload(missed, "");
    CHECK(mp.at("agent_id").is_null());
    CHECK(mp.at("answered_at").is_null());
    CHECK(mp.at("ended_at").is_null());
    CHECK(mp.at("setup_ms").is_null());
    // 遥测入参：服务端要求 end_reason 为枚举、in_business_hours 为 bool
    CHECK_EQ(mp.at("end_reason").str(), std::string("busy"));
    CHECK_EQ(mp.at("in_business_hours").as_bool(), false);
    CHECK_EQ(mp.at("caller_kind").str(), std::string("external"));

    // deployment.state 基线：19 + 3 键
    DeploymentBaseline b;
    b.app_version = "1.0.0";
    b.runtime_release = "1.1.0";
    b.runtime_revision = "rev1";
    b.platform = "darwin/arm64";
    b.settings_baseline = default_settings_baseline("4dd560c2-dacb-4f62-9009-545ea2e63984");
    b.relay_baseline = relay_baseline(30, 60, true);
    CHECK_EQ(b.settings_baseline.size(), static_cast<size_t>(19));
    CHECK_EQ(b.relay_baseline.size(), static_cast<size_t>(3));
    CHECK_EQ(b.settings_baseline.at("pipecat_agent_id").str(),
             std::string("4dd560c2-dacb-4f62-9009-545ea2e63984"));
    const Json dp = build_deployment_state_payload(b);
    CHECK_EQ(dp.at("python").str(), std::string("qt6"));
    CHECK_EQ(dp.at("baseline").at("settings").size(), static_cast<size_t>(19));
    CHECK_EQ(dp.at("baseline").at("relay").size(), static_cast<size_t>(3));
    const std::string h1 = deployment_state_hash(dp);
    CHECK_EQ(h1, sha256_hex(dp.canonical()));
    // 规范化后键序不同但内容相同 → 同哈希；内容变化 → 哈希变化
    Json dp2;
    CHECK(Json::parse(dp.dump(2), dp2));
    CHECK_EQ(deployment_state_hash(dp2), h1);
    b.relay_baseline["report_enabled"] = Json(false);
    CHECK(deployment_state_hash(build_deployment_state_payload(b)) != h1);
}

TEST(telemetry_manifest_validation_whitelist) {
    ManifestOverrides ov;
    std::string code;
    const Json ok = sample_manifest(15);
    CHECK(validate_manifest(ok, &ov, &code));
    CHECK_EQ(ov.version, 15);
    CHECK_EQ(ov.settings.at("pipecat_agent_id").str(),
             std::string("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
    CHECK_EQ(ov.relay.at("heartbeat_interval_seconds").as_int(), 20);
    CHECK(ov.settings.at("transfer_blocked_extensions").is_null());

    auto mutate = [&](const std::string& section, const std::string& key, const Json& value) {
        Json doc = sample_manifest(15);
        doc[section][key] = value;
        return doc;
    };
    auto expect_invalid = [&](const Json& doc, const std::string& expect_code) {
        ManifestOverrides o;
        std::string c;
        const bool ok2 = validate_manifest(doc, &o, &c);
        CHECK(!ok2);
        CHECK_EQ(c, expect_code);
    };
    expect_invalid(mutate("settings", "pipecat_agent_id", Json("not-a-uuid")),
                   "invalid-value:pipecat_agent_id");
    expect_invalid(mutate("settings", "pipecat_agent_id", Json()), "invalid-value:pipecat_agent_id");
    expect_invalid(mutate("settings", "business_hours_start", Json("24:00")),
                   "invalid-value:business_hours_start");
    expect_invalid(mutate("settings", "business_hours_end", Json("9:00")),
                   "invalid-value:business_hours_end");
    expect_invalid(mutate("settings", "business_timezone", Json("Mars/Olympus")),
                   "invalid-value:business_timezone");
    expect_invalid(mutate("settings", "transfer_extension", Json("80a")),
                   "invalid-value:transfer_extension");
    expect_invalid(mutate("settings", "transfer_method", Json("http")),
                   "invalid-value:transfer_method");
    expect_invalid(mutate("settings", "transfer_on_hold", Json("false")),
                   "invalid-value:transfer_on_hold");
    expect_invalid(mutate("settings", "transfer_allowed_extensions", Json("1000-2999,bad")),
                   "invalid-value:transfer_allowed_extensions");
    expect_invalid(mutate("settings", "transfer_blocked_extensions", Json("")),
                   "invalid-value:transfer_blocked_extensions");
    expect_invalid(mutate("settings", "transfer_failover_extensions", Json("1806,abc")),
                   "invalid-value:transfer_failover_extensions");
    expect_invalid(mutate("settings", "transfer_failover_timeout", Json(4)),
                   "invalid-value:transfer_failover_timeout");
    expect_invalid(mutate("settings", "max_concurrent_calls", Json(51)),
                   "invalid-value:max_concurrent_calls");
    expect_invalid(mutate("settings", "max_call_duration", Json(29)),
                   "invalid-value:max_call_duration");
    expect_invalid(mutate("settings", "transfer_extension_max_length", Json(16)),
                   "invalid-value:transfer_extension_max_length");
    expect_invalid(mutate("relay", "heartbeat_interval_seconds", Json(9)),
                   "invalid-value:heartbeat_interval_seconds");
    expect_invalid(mutate("relay", "report_interval_seconds", Json(3601)),
                   "invalid-value:report_interval_seconds");
    expect_invalid(mutate("relay", "report_enabled", Json(1)), "invalid-value:report_enabled");
    // min > max
    {
        Json doc = sample_manifest(15);
        doc["settings"]["transfer_extension_min_length"] = Json(8);
        doc["settings"]["transfer_extension_max_length"] = Json(6);
        expect_invalid(doc, "invalid-value:transfer_extension_min_length");
    }
    // 整份结构错误
    expect_invalid(Json(), "invalid-manifest");
    expect_invalid(Json::array(), "invalid-manifest");
    {
        Json doc = sample_manifest(15);
        doc["version"] = Json(0);
        expect_invalid(doc, "invalid-manifest");
    }
    {
        Json doc = sample_manifest(15);
        doc["settings"] = Json::array();
        expect_invalid(doc, "invalid-manifest");
    }
    // 未知键忽略并告警（仍通过）
    {
        Json doc = sample_manifest(15);
        doc["settings"]["future_key"] = Json("x");
        doc["relay"]["future_relay_key"] = Json(1);
        ManifestOverrides o;
        std::string c;
        CHECK(validate_manifest(doc, &o, &c));
        CHECK_EQ(o.unknown_keys.size(), static_cast<size_t>(2));
    }
    // 区间判断
    CHECK(extension_in_ranges("1000-2999", "1500"));
    CHECK(extension_in_ranges("1000-2999", "1000"));
    CHECK(!extension_in_ranges("1000-2999", "3000"));
    CHECK(extension_in_ranges("8005,1806-1810", "8005"));
    CHECK(extension_in_ranges("1806-1810-", "1807"));  // 容错：向后解析
    CHECK(!extension_in_ranges("", "8005"));
}

TEST(relay_service_heartbeat_manifest_apply_reject_restore) {
    RelayFixture f;
    f.settings.set("ai.agent_id", Json(std::string(kLocalAgent)));
    const int64_t now = f.clock.now_ms();
    f.svc->start(now);
    const std::string inst = f.settings.get_string("telemetry.instance_id");
    CHECK_EQ(inst.size(), static_cast<size_t>(36));
    CHECK(inst != "6f1c9a52-0d0e-4a1e-9d3f-2b7c8e5a1f44");

    // 首次 tick：心跳 + 拉取 manifest（版本 15）
    f.svc->tick(now);
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 1);
    CHECK_EQ(f.http.count("GET", "/manifest"), 1);
    // 校验请求头与心跳体
    for (const auto& q : f.http.requests) {
        if (q.method == "POST") {
            CHECK_EQ(q.headers.at("Authorization"), std::string("Bearer sipn_secret_token"));
            Json body;
            CHECK(Json::parse(q.body, body));
            CHECK_EQ(body.at("instance_id").str(), inst);
            CHECK_EQ(body.at("app_version").str(), std::string("1.0.0"));
            CHECK_EQ(body.at("outbox").at("pending").as_int(), 0);
            CHECK(!body.contains("tenant"));
        }
        // 令牌不得出现在 URL
        CHECK(q.url.find("sipn_secret_token") == std::string::npos);
    }
    RelayStats st = f.svc->stats(now);
    CHECK_EQ(st.applied_manifest_version, 15);
    CHECK_EQ(st.rejected_manifest_version, -1);
    CHECK(st.manifest_error.empty());
    CHECK_EQ(st.heartbeat_interval_sec, 20);
    CHECK_EQ(st.report_interval_sec, 120);
    CHECK(!st.report_enabled);
    CHECK_EQ(st.last_heartbeat_success_at, now);
    // 应用：agent_id 规范小写；策略生效
    CHECK_EQ(f.settings.get_string("ai.agent_id"),
             std::string("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
    CHECK_EQ(f.svc->policy_transfer_extension(), std::string("8010"));
    CHECK_EQ(f.svc->policy_allowed_ranges(), std::string("8000-8999"));
    CHECK_EQ(f.svc->policy_min_len(), 3);
    CHECK_EQ(f.svc->policy_max_len(), 6);
    CHECK_EQ(f.svc->policy_max_concurrent_calls(), 4);
    CHECK_EQ(f.svc->policy_max_call_duration(), 600);

    // 同版本心跳不重复拉取 manifest（20 s 间隔）
    f.clock.advance(21000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 2);
    CHECK_EQ(f.http.count("GET", "/manifest"), 1);

    // 平台发新版本 16，但 manifest 非法 → 整份拒绝，保留 15
    f.manifest_version = 16;
    f.manifest_body = sample_manifest(16).dump();
    f.manifest_body.replace(f.manifest_body.find("600"), 3, "20");  // max_call_duration = 20 非法
    f.clock.advance(21000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("GET", "/manifest"), 2);
    st = f.svc->stats(f.clock.now_ms());
    CHECK_EQ(st.applied_manifest_version, 15);
    CHECK_EQ(st.rejected_manifest_version, 16);
    CHECK_EQ(st.manifest_error, std::string("invalid-value:max_call_duration"));
    CHECK_EQ(f.svc->policy_max_call_duration(), 600);  // 仍为旧值
    CHECK_EQ(f.settings.get_string("ai.agent_id"),
             std::string("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"));
    // 已拒绝版本不再重拉
    f.clock.advance(21000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 4);
    CHECK_EQ(f.http.count("GET", "/manifest"), 2);

    // 平台发版本 17 合法（缺 pipecat_agent_id → 恢复本地启动基线）
    {
        Json doc = sample_manifest(17);
        doc["settings"].erase("pipecat_agent_id");
        doc["settings"]["transfer_extension"] = Json("8020");
        doc["relay"]["heartbeat_interval_seconds"] = Json(25);
        f.manifest_body = doc.dump();
        f.manifest_version = 17;
    }
    f.clock.advance(21000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("GET", "/manifest"), 3);
    st = f.svc->stats(f.clock.now_ms());
    CHECK_EQ(st.applied_manifest_version, 17);
    CHECK_EQ(st.rejected_manifest_version, -1);
    CHECK(st.manifest_error.empty());
    CHECK_EQ(f.svc->policy_transfer_extension(), std::string("8020"));
    CHECK_EQ(st.heartbeat_interval_sec, 25);
    CHECK_EQ(f.settings.get_string("ai.agent_id"), std::string(kLocalAgent));

    // 模拟重启（新服务实例）：离线恢复 last-good manifest（版本 17 生效）
    {
        f.settings.set("ai.agent_id", Json(std::string(kLocalAgent)));
        RelayService svc2(f.db, f.settings, f.kc, f.http, f.clock, RelayFixture::runtime());
        svc2.start(f.clock.now_ms());
        svc2.set_jitter_rand01(0.5);
        svc2.tick(f.clock.now_ms() + 1000);  // 会立刻发心跳，但响应 mv 仍为 17（与 applied 相同，不拉取）
        const RelayStats st2 = svc2.stats(f.clock.now_ms() + 1000);
        CHECK_EQ(st2.applied_manifest_version, 17);
        CHECK_EQ(st2.heartbeat_interval_sec, 25);
        CHECK_EQ(svc2.policy_transfer_extension(), std::string("8020"));
        // manifest 17 缺失 pipecat_agent_id → 离线恢复为启动基线（本地 ai.agent_id）
        CHECK_EQ(f.settings.get_string("ai.agent_id"), std::string(kLocalAgent));
    }
}

TEST(relay_service_auth_failure_keeps_retrying_with_backoff) {
    RelayFixture f;
    f.settings.set("ai.agent_id", Json(std::string(kLocalAgent)));
    f.heartbeat_status = 401;
    const int64_t t0 = f.clock.now_ms();
    f.svc->start(t0);
    f.svc->tick(t0);
    RelayStats st = f.svc->stats(t0);
    CHECK_EQ(st.heartbeat_error, std::string("unauthorized"));
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 1);
    // 失败等待 = max(心跳间隔 30 s, backoff(1)=5 s) = 30 s（±20%，固定中位即 30 s）
    f.clock.advance(29000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 1);
    f.clock.advance(2000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 2);
    // 401 不熔断：继续重试（第 2 次失败后 max(30 s, backoff(2)=10 s) = 30 s）
    f.clock.advance(29000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 2);
    f.clock.advance(2000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 3);
    // 恢复 200 → 错误清除并可拉取 manifest
    f.heartbeat_status = 200;
    f.clock.advance(31000);
    f.svc->tick(f.clock.now_ms());
    st = f.svc->stats(f.clock.now_ms());
    CHECK(st.heartbeat_error.empty());
    CHECK_EQ(st.applied_manifest_version, 15);
}

TEST(relay_service_outbox_delivery_and_status_handling) {
    RelayFixture f;
    f.settings.set("ai.agent_id", Json(std::string(kLocalAgent)));
    {   // 本组测试事件投递，manifest 开启 report_enabled
        Json m = sample_manifest(15);
        m["relay"]["report_enabled"] = Json(true);
        f.manifest_body = m.dump();
    }
    const int64_t now = f.clock.now_ms();
    f.svc->start(now);
    // 遥测开启时入队
    CHECK(f.svc->emit_call_record(f.record("c-1", "13800135621", now - 60000), "", now));
    CHECK(f.svc->emit_call_record(f.record("c-2", "13900139000", now - 30000), "", now));
    // deployment.state 去重
    DeploymentBaseline b;
    b.app_version = "1.0.0";
    b.platform = "darwin/arm64";
    b.settings_baseline = default_settings_baseline(kLocalAgent);
    b.relay_baseline = relay_baseline(30, 60, true);
    CHECK(f.svc->emit_deployment_state(b, now));
    CHECK(!f.svc->emit_deployment_state(b, now + 1000));  // 同哈希且 pending → 不新建
    b.app_version = "1.0.1";
    CHECK(f.svc->emit_deployment_state(b, now + 2000));   // 不同 → 新建
    RelayStats st = f.svc->stats(now);
    CHECK_EQ(st.pending, 4);

    // 首次投递：2 accepted + 1 duplicate + 1 rejected(invalid-payload)
    f.events_handler_mode = 1;
    CHECK(f.svc->drain_events_now(now));
    st = f.svc->stats(now);
    CHECK_EQ(st.pending, 0);
    CHECK_EQ(st.sent, 3);
    CHECK_EQ(st.rejected, 1);
    CHECK(st.events_error.empty());
    CHECK_EQ(st.last_events_success_at, now);
    // 请求体检查
    Json sent_body;
    CHECK(Json::parse(f.events_last_body, sent_body));
    CHECK_EQ(sent_body.at("events").size(), static_cast<size_t>(4));
    const std::string rejected_id =
        f.db.query_rows("SELECT event_id FROM relay_outbox WHERE status='rejected';")[0][0].as_text();
    CHECK_EQ(f.db.query_rows("SELECT reason FROM relay_outbox WHERE event_id=?;",
                             {SqlValue::text(rejected_id)})[0][0].as_text(),
             std::string("invalid-payload"));
    // 成功投递后批大小翻倍，但封顶为配置上限（默认 100）
    CHECK_EQ(f.svc->stats(now).batch_size, 100);

    // 503 + Retry-After=7：保留 pending，退避至少 7 s
    f.events_handler_mode = 0;
    f.events_status = 503;
    f.events_retry_after = "7";
    CHECK(f.svc->emit_call_record(f.record("c-3", "13700137000", now), "", now + 10000));
    CHECK(f.svc->drain_events_now(now + 10000));
    st = f.svc->stats(now + 10000);
    CHECK_EQ(st.pending, 1);
    CHECK_EQ(st.events_error, std::string("http-5xx"));
    CHECK(f.http.count("POST", "/events") == 2);
    // 5 s 内不重试（Retry-After 7 s）
    f.svc->tick(now + 16000);
    CHECK_EQ(f.http.count("POST", "/events"), 2);
    // 429 rate-limited
    f.events_status = 429;
    f.events_retry_after = "3";
    f.clock.advance(20000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.http.count("POST", "/events"), 3);
    CHECK_EQ(f.svc->stats(f.clock.now_ms()).events_error, std::string("rate-limited"));
    CHECK_EQ(f.svc->stats(f.clock.now_ms()).pending, 1);
    // 401 → unauthorized，保留 pending
    f.events_status = 401;
    f.clock.advance(20000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.svc->stats(f.clock.now_ms()).events_error, std::string("unauthorized"));
    CHECK_EQ(f.svc->stats(f.clock.now_ms()).pending, 1);
    // 恢复 200 → 送达
    f.events_status = 200;
    f.events_retry_after.clear();
    f.clock.advance(70000);
    f.svc->tick(f.clock.now_ms());
    CHECK_EQ(f.svc->stats(f.clock.now_ms()).pending, 0);
    CHECK_EQ(f.svc->stats(f.clock.now_ms()).events_error, std::string(""));

    // 400 单条 → 终态 rejected(server-refused)
    f.events_status = 400;
    const int64_t now2 = f.clock.now_ms() + 1000;
    CHECK(f.svc->emit_call_record(f.record("c-4", "13600136000", now2), "", now2));
    CHECK(f.svc->drain_events_now(now2));
    const auto rej = f.db.query_rows(
        "SELECT reason FROM relay_outbox WHERE status='rejected' ORDER BY created_at DESC LIMIT 1;");
    CHECK(!rej.empty());
    if (!rej.empty()) CHECK_EQ(rej[0][0].as_text(), std::string("server-refused"));
    f.events_status = 200;
}

TEST(relay_service_retention_eviction_and_disabled) {
    RelayFixture f;
    const int64_t now = f.clock.now_ms();
    // 预置：1 条 31 天前 sent、1 条 31 天前 rejected、1 条 31 天前 pending、2 条近期 pending
    auto insert = [&](const std::string& id, const std::string& status, int64_t created) {
        CHECK(f.db.exec(
            "INSERT INTO relay_outbox(event_id,type,schema_version,occurred_at,payload,status,attempts,"
            "reason,created_at,payload_hash) VALUES(?,?,?,?,?,?,0,'',?,?);",
            {SqlValue::text(id), SqlValue::text("call.record"), SqlValue::integer(1),
             SqlValue::text(iso8601_utc(created)), SqlValue::text("{}"), SqlValue::text(status),
             SqlValue::integer(created), SqlValue::text("h")}));
    };
    const int64_t old = now - 31LL * 86400000LL;
    insert("old-sent", "sent", old);
    insert("old-rejected", "rejected", old);
    insert("old-pending", "pending", old);
    insert("new-pending-1", "pending", now - 2000);
    insert("new-pending-2", "pending", now - 1000);

    // 保留期清理：终态旧行删除；pending 不受保留期影响
    const int removed = f.svc->cleanup_outbox(now, 30, 50000);
    CHECK_EQ(removed, 2);
    CHECK_EQ(f.db.query_int("SELECT COUNT(*) FROM relay_outbox WHERE event_id IN ('old-sent','old-rejected');"), 0);
    CHECK_EQ(f.db.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='pending';"), 3);

    // 满额驱逐最旧 pending → dropped_total 累加
    const int removed2 = f.svc->cleanup_outbox(now, 30, 2);
    CHECK_EQ(removed2, 1);
    CHECK_EQ(f.db.query_int("SELECT COUNT(*) FROM relay_outbox WHERE event_id='old-pending';"), 0);
    CHECK_EQ(f.db.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='pending';"), 2);
    CHECK_EQ(f.svc->stats(now).dropped, 1);
    CHECK_EQ(f.svc->cleanup_outbox(now, 30, 50000), 0);

    // 心跳体反映 outbox 健康（pending / oldest / dropped）
    f.svc->start(now);
    f.svc->tick(now);
    bool has_hb = false;
    for (const auto& q : f.http.requests) {
        if (q.method != "POST" || q.url.find("/heartbeat") == std::string::npos) continue;
        has_hb = true;
        Json body;
        CHECK(Json::parse(q.body, body));
        CHECK_EQ(body.at("outbox").at("pending").as_int(), 2);
        CHECK_EQ(body.at("outbox").at("dropped").as_int(), 1);
        CHECK(body.at("outbox").at("oldest_pending_age_s").as_number() > 0);
    }
    CHECK(has_hb);

    // 遥测关闭：不产生新事件
    f.settings.set("telemetry.enabled", Json(false));
    const int before = static_cast<int>(f.db.query_int("SELECT COUNT(*) FROM relay_outbox;"));
    CHECK(!f.svc->emit_call_record(f.record("c-off", "13800135621", now), "", now));
    CHECK(!f.svc->emit_deployment_state(DeploymentBaseline{}, now));
    CHECK_EQ(static_cast<int>(f.db.query_int("SELECT COUNT(*) FROM relay_outbox;")), before);
    f.svc->tick(now + 100000);
    CHECK_EQ(f.http.count("POST", "/heartbeat"), 1);  // 不再发心跳
}
