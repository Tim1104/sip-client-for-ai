// SPDX-License-Identifier: GPL-3.0-or-later
#include "telemetry/relay_service.h"

#include <algorithm>
#include <cmath>

#include "core/crypto.h"
#include "core/rules/config_rules.h"

namespace calldesk::telemetry {

RelayService::RelayService(Database& db, SettingsStore& settings, Keychain& keychain,
                           IRelayHttp& http, Clock& clock, RelayRuntimeInfo runtime)
    : db_(db), settings_(settings), keychain_(keychain), http_(http), clock_(clock),
      runtime_(std::move(runtime)) {}

bool RelayService::enabled() const { return settings_.get_bool("telemetry.enabled", false); }

std::string RelayService::base_url() const {
    return rules::trim(settings_.get_string("telemetry.relay_base_url"));
}

std::string RelayService::state_get(const std::string& key, const std::string& def) {
    const auto rows = db_.query_rows("SELECT value FROM relay_state WHERE key = ?;",
                                     {SqlValue::text(key)});
    if (rows.empty()) return def;
    return rows[0][0].as_text();
}

void RelayService::state_set(const std::string& key, const std::string& value) {
    db_.exec("INSERT OR REPLACE INTO relay_state(key, value) VALUES(?,?);",
             {SqlValue::text(key), SqlValue::text(value)});
}

void RelayService::load_persisted_state() {
    applied_version_ = std::atoi(state_get("applied_version", "0").c_str());
    rejected_version_ = std::atoi(state_get("rejected_version", "-1").c_str());
    manifest_error_ = state_get("manifest_error", "");
    dropped_total_ = std::atoi(state_get("dropped_total", "0").c_str());
}

void RelayService::persist_state() {
    state_set("instance_id", instance_id_);
    state_set("applied_version", std::to_string(applied_version_));
    state_set("rejected_version", std::to_string(rejected_version_));
    state_set("manifest_error", manifest_error_);
    state_set("dropped_total", std::to_string(dropped_total_));
}

void RelayService::start(int64_t now_ms) {
    baseline_agent_id_ = settings_.get_string("ai.agent_id");
    baseline_hb_interval_ = settings_.get_int("telemetry.heartbeat_interval_sec", 30);
    baseline_report_interval_ = settings_.get_int("telemetry.report_interval_sec", 60);
    if (baseline_hb_interval_ < 10) baseline_hb_interval_ = 10;
    if (baseline_hb_interval_ > 300) baseline_hb_interval_ = 300;
    if (baseline_report_interval_ < 10) baseline_report_interval_ = 10;
    if (baseline_report_interval_ > 3600) baseline_report_interval_ = 3600;

    instance_id_ = state_get("instance_id", "");
    if (instance_id_.empty()) {
        instance_id_ = uuid_v4();
        state_set("instance_id", instance_id_);
    }
    if (settings_.get_string("telemetry.instance_id") != instance_id_) {
        settings_.set("telemetry.instance_id", Json(instance_id_));
    }
    load_persisted_state();

    // 有效配置 = 本地基线，若有 last-good manifest 则离线恢复（被拒/损坏缓存忽略）
    effective_ = Json::object();
    effective_["settings"] = default_settings_baseline(baseline_agent_id_);
    effective_["relay"] = relay_baseline(baseline_hb_interval_, baseline_report_interval_, true);
    const std::string cached = state_get("manifest", "");
    if (!cached.empty()) {
        Json doc;
        ManifestOverrides ov;
        std::string code;
        if (Json::parse(cached, doc) && validate_manifest(doc, &ov, &code)) {
            Json s = default_settings_baseline(baseline_agent_id_);
            for (const auto& kv : ov.settings.members()) s[kv.first] = kv.second;
            effective_["settings"] = s;
            Json r = relay_baseline(baseline_hb_interval_, baseline_report_interval_, true);
            for (const auto& kv : ov.relay.members()) r[kv.first] = kv.second;
            effective_["relay"] = r;
            if (applied_version_ <= 0) applied_version_ = ov.version;
        }
    }

    // 离线恢复 last-good manifest 时同步 ai.agent_id（缺失/非法 → 启动基线）
    {
        std::string agent = baseline_agent_id_;
        const Json& eff_agent = effective_["settings"].at("pipecat_agent_id");
        if (eff_agent.is_string() && !eff_agent.as_string().empty()) {
            agent = eff_agent.as_string();
        }
        if (settings_.get_string("ai.agent_id") != agent) {
            settings_.set("ai.agent_id", Json(agent));
        }
    }

    started_at_ms_ = now_ms;
    started_ = true;
    next_heartbeat_ms_ = now_ms;  // 首次立即（参考实现为 0–5 s 随机延迟）
    next_events_ms_ = now_ms + static_cast<int64_t>(
        effective_["relay"].at("report_interval_seconds").as_int(baseline_report_interval_)) * 1000;
}

void RelayService::shutdown() {
    started_ = false;
    next_heartbeat_ms_ = 0;
    next_events_ms_ = 0;
}

double RelayService::next_rand() {
    if (has_fixed_rand_) return fixed_rand01_;
    std::uniform_real_distribution<double> dist(0.0, 1.0);
    return dist(rng_);
}

std::map<std::string, std::string> RelayService::auth_headers() const {
    std::map<std::string, std::string> h;
    h["Accept"] = "application/json";
    h["Content-Type"] = "application/json";
    std::string token;
    const std::string ref = settings_.get_string("telemetry.node_token_ref", "keychain://relay.node_token");
    keychain_.get(keychain_key_from_ref(ref), token);
    if (!token.empty()) h["Authorization"] = "Bearer " + token;
    return h;
}

bool RelayService::emit_call_record(const CallRecord& rec, const std::string& agent_id,
                                    int64_t now_ms) {
    if (!enabled()) return false;
    if (instance_id_.empty()) {
        instance_id_ = state_get("instance_id", "");
        if (instance_id_.empty()) {
            instance_id_ = uuid_v4();
            state_set("instance_id", instance_id_);
        }
    }
    const std::string event_id = uuid_v4();
    const int64_t occurred = rec.ended_at > 0 ? rec.ended_at : now_ms;
    const Json payload = build_call_record_payload(rec, agent_id);
    const std::string canon = payload.canonical();
    const bool ok = db_.exec(
        "INSERT INTO relay_outbox(event_id, type, schema_version, occurred_at, payload, status, "
        "attempts, reason, created_at, sent_at, payload_hash) VALUES(?,?,?,?,?,'pending',0,'',?,NULL,?);",
        {SqlValue::text(event_id), SqlValue::text("call.record"), SqlValue::integer(1),
         SqlValue::text(iso8601_utc(occurred)), SqlValue::text(canon), SqlValue::integer(now_ms),
         SqlValue::text(sha256_hex(canon))});
    if (!ok) return false;
    return true;
}

bool RelayService::emit_deployment_state(const DeploymentBaseline& baseline, int64_t now_ms) {
    if (!enabled()) return false;
    if (instance_id_.empty()) {
        instance_id_ = state_get("instance_id", "");
        if (instance_id_.empty()) {
            instance_id_ = uuid_v4();
            state_set("instance_id", instance_id_);
        }
    }
    const Json payload = build_deployment_state_payload(baseline);
    const std::string canon = payload.canonical();
    const std::string hash = sha256_hex(canon);
    const auto last = db_.query_rows(
        "SELECT payload_hash, status FROM relay_outbox WHERE type = 'deployment.state' "
        "ORDER BY created_at DESC, rowid DESC LIMIT 1;");
    if (!last.empty()) {
        const std::string last_hash = last[0][0].as_text();
        const std::string last_status = last[0][1].as_text();
        if (last_hash == hash && (last_status == "pending" || last_status == "sent")) {
            return false;  // 相同且未终结：不新建
        }
    }
    const std::string event_id = uuid_v4();
    return db_.exec(
        "INSERT INTO relay_outbox(event_id, type, schema_version, occurred_at, payload, status, "
        "attempts, reason, created_at, sent_at, payload_hash) VALUES(?,?,?,?,?,'pending',0,'',?,NULL,?);",
        {SqlValue::text(event_id), SqlValue::text("deployment.state"), SqlValue::integer(1),
         SqlValue::text(iso8601_utc(now_ms)), SqlValue::text(canon), SqlValue::integer(now_ms),
         SqlValue::text(hash)});
}

std::vector<RelayService::OutboxRow> RelayService::fetch_pending(int limit) {
    std::vector<OutboxRow> out;
    const auto rows = db_.query_rows(
        "SELECT event_id, type, schema_version, occurred_at, payload, attempts FROM relay_outbox "
        "WHERE status = 'pending' ORDER BY created_at ASC, rowid ASC LIMIT ?;",
        {SqlValue::integer(limit)});
    for (const SqlRow& r : rows) {
        OutboxRow o;
        o.event_id = r[0].as_text();
        o.type = r[1].as_text();
        o.schema_version = static_cast<int>(r[2].as_int());
        o.occurred_at = r[3].as_text();
        o.payload = r[4].as_text();
        o.attempts = static_cast<int>(r[5].as_int());
        out.push_back(o);
    }
    return out;
}

void RelayService::mark_sent(const std::string& event_id, int64_t now) {
    db_.exec("UPDATE relay_outbox SET status='sent', sent_at=?, attempts=attempts+1, reason='' "
             "WHERE event_id = ?;",
             {SqlValue::integer(now), SqlValue::text(event_id)});
}

void RelayService::mark_rejected(const std::string& event_id, const std::string& reason) {
    db_.exec("UPDATE relay_outbox SET status='rejected', reason=?, attempts=attempts+1 "
             "WHERE event_id = ?;",
             {SqlValue::text(reason), SqlValue::text(event_id)});
}

void RelayService::bump_attempts(const std::string& event_id) {
    db_.exec("UPDATE relay_outbox SET attempts=attempts+1 WHERE event_id = ?;",
             {SqlValue::text(event_id)});
}

std::string RelayService::pick_error(const RelayHttpResponse& r, int& retry_after_sec) {
    retry_after_sec = 0;
    if (r.status == 0) return r.error == "timeout" ? "timeout" : "network";
    // 数字型 Retry-After（秒，封顶 3600 s）仅对 429 / 503 生效；非数字忽略（retry-after-invalid）
    if ((r.status == 429 || r.status == 503) && !r.retry_after.empty()) {
        bool digits = true;
        for (char c : r.retry_after) {
            if (c < '0' || c > '9') digits = false;
        }
        if (digits) {
            retry_after_sec = std::min(3600, std::atoi(r.retry_after.c_str()));
        }
    }
    if (r.status == 401 || r.status == 403) return "unauthorized";
    if (r.status == 429) return "rate-limited";
    if (r.status == 400 || r.status == 409 || r.status == 413 || r.status == 422) {
        return "server-refused";
    }
    if (r.status >= 500) return "http-5xx";
    if (r.status >= 200 && r.status < 300) return std::string();
    return "network";
}

void RelayService::schedule_heartbeat(int64_t now) {
    const int interval = static_cast<int>(
        effective_["relay"].at("heartbeat_interval_seconds").as_int(baseline_hb_interval_));
    int64_t wait = heartbeat_wait_ms(interval, hb_failures_, 0.2, next_rand());
    // 429：Retry-After 优先（只增不减抖动）
    if (heartbeat_error_ == "rate-limited" && retry_after_hb_sec_ > 0) {
        const int64_t ra = static_cast<int64_t>(retry_after_hb_sec_) * 1000;
        if (ra > wait) wait = ra + static_cast<int64_t>(ra * 0.2 * next_rand());
    }
    next_heartbeat_ms_ = now + wait;
}

void RelayService::schedule_events(int64_t now, bool refused_multi) {
    const int interval = static_cast<int>(
        effective_["relay"].at("report_interval_seconds").as_int(baseline_report_interval_));
    // 普通失败：backoff(n)；400/409/413/422 多条减半后：等下一个 report_interval
    int64_t wait_ms = 0;
    if (refused_multi) {
        wait_ms = apply_jitter_ms(static_cast<int64_t>(interval) * 1000, 0.2, next_rand());
    } else {
        wait_ms = events_wait_ms(interval, ev_failures_, false, 0.2, next_rand());
    }
    // 429/503 的 Retry-After 优先于退避，叠加只增不减的抖动
    if (retry_after_ev_sec_ > 0) {
        const int64_t ra = static_cast<int64_t>(retry_after_ev_sec_) * 1000;
        const int64_t with_jitter =
            ra + static_cast<int64_t>(static_cast<double>(ra) * 0.2 * next_rand());
        if (with_jitter > wait_ms) wait_ms = with_jitter;
    }
    next_events_ms_ = now + wait_ms;
}

void RelayService::do_heartbeat(int64_t now) {
    if (instance_id_.empty()) start(now);
    retry_after_hb_sec_ = 0;
    const int pending = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='pending';"));
    const int rejected = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='rejected';"));
    const int64_t oldest = db_.query_int(
        "SELECT COALESCE(MIN(created_at), 0) FROM relay_outbox WHERE status='pending';");

    HeartbeatInput in;
    in.instance_id = instance_id_;
    in.sent_at_ms = now;
    in.started_at_ms = started_at_ms_ > 0 ? started_at_ms_ : now;
    in.app_version = runtime_.app_version;
    in.platform = runtime_.platform;
    in.arch = runtime_.arch;
    in.runtime_release = runtime_.runtime_release;
    in.runtime_revision = runtime_.runtime_revision;
    in.sip_registered = sip_registered_fn_ ? sip_registered_fn_() : false;
    in.active_calls = active_calls_fn_ ? active_calls_fn_() : 0;
    in.outbox_pending = pending;
    in.oldest_pending_age_s = (pending > 0 && oldest > 0)
                                  ? static_cast<double>(std::max<int64_t>(0, now - oldest)) / 1000.0
                                  : 0.0;
    in.outbox_rejected = rejected;
    in.dropped = dropped_total_;
    in.last_success_at_ms = std::max(last_heartbeat_success_at_, last_events_success_at_);
    in.last_error = !heartbeat_error_.empty() ? heartbeat_error_ : events_error_;
    in.applied_version = applied_version_ > 0 ? applied_version_ : -1;
    in.rejected_version = rejected_version_ >= 0 ? rejected_version_ : -1;
    in.manifest_error = manifest_error_;
    in.heartbeat_interval_seconds = effective_["relay"].at("heartbeat_interval_seconds").as_int(30);
    in.report_interval_seconds = effective_["relay"].at("report_interval_seconds").as_int(60);
    in.report_enabled = effective_["relay"].at("report_enabled").as_bool(true);

    const RelayHttpResponse resp =
        http_.post(join_relay_url(base_url(), "/heartbeat"), build_heartbeat_body(in).dump(),
                   auth_headers());
    if (resp.status == 200) {
        int mv = -1;
        if (!parse_heartbeat_response(resp.body, &mv)) {
            ++hb_failures_;
            heartbeat_error_ = "bad-request";
        } else {
            hb_failures_ = 0;
            heartbeat_error_.clear();
            last_heartbeat_success_at_ = now;
            if (mv >= 0 && mv != applied_version_ && mv != rejected_version_) {
                fetch_manifest(mv);
            }
        }
    } else {
        int ra = 0;
        heartbeat_error_ = pick_error(resp, ra);
        retry_after_hb_sec_ = ra;
        ++hb_failures_;
    }
    schedule_heartbeat(now);
}

bool RelayService::heartbeat_now(int64_t now) {
    if (!enabled()) return false;
    if (!started_) start(now);
    do_heartbeat(now);
    return heartbeat_error_.empty();
}

void RelayService::fetch_manifest(int expected_version) {
    const RelayHttpResponse resp =
        http_.get(join_relay_url(base_url(), "/manifest"), auth_headers());
    if (resp.status != 200) {
        manifest_error_ = "fetch-failed";
        persist_state();
        return;
    }
    Json doc;
    if (!Json::parse(resp.body, doc)) {
        rejected_version_ = expected_version;
        manifest_error_ = "invalid-manifest";
        persist_state();
        return;
    }
    ManifestOverrides ov;
    std::string code;
    if (!validate_manifest(doc, &ov, &code)) {
        rejected_version_ = expected_version;
        manifest_error_ = code;
        persist_state();
        return;
    }
    // 先持久化 last-good 再应用（写库失败 → persist-failed 拒绝）
    if (!db_.exec("INSERT OR REPLACE INTO relay_state(key, value) VALUES('manifest', ?);",
                  {SqlValue::text(doc.dump())})) {
        rejected_version_ = expected_version;
        manifest_error_ = "persist-failed";
        persist_state();
        return;
    }
    applied_version_ = ov.version;
    rejected_version_ = -1;
    manifest_error_.clear();

    Json s = default_settings_baseline(baseline_agent_id_);
    for (const auto& kv : ov.settings.members()) s[kv.first] = kv.second;
    Json r = relay_baseline(baseline_hb_interval_, baseline_report_interval_, true);
    for (const auto& kv : ov.relay.members()) r[kv.first] = kv.second;
    effective_["settings"] = s;
    effective_["relay"] = r;
    persist_state();

    // 本地字段同步：agent_id 下一次 INVITE 生效（缺失/移除 → 恢复启动基线）
    std::string agent = baseline_agent_id_;
    if (const Json* a = s.find("pipecat_agent_id"); a && a->is_string() && !a->as_string().empty()) {
        agent = a->as_string();
    }
    if (settings_.get_string("ai.agent_id") != agent) {
        settings_.set("ai.agent_id", Json(agent));
    }
}

int RelayService::policy_min_len() const {
    return static_cast<int>(effective_.at("settings").at("transfer_extension_min_length").as_int(3));
}
int RelayService::policy_max_len() const {
    return static_cast<int>(effective_.at("settings").at("transfer_extension_max_length").as_int(6));
}
std::string RelayService::policy_allowed_ranges() const {
    const Json& v = effective_.at("settings").at("transfer_allowed_extensions");
    return v.is_string() ? v.as_string() : std::string();
}
std::string RelayService::policy_blocked_ranges() const {
    const Json& v = effective_.at("settings").at("transfer_blocked_extensions");
    return v.is_string() ? v.as_string() : std::string();
}
std::string RelayService::policy_transfer_extension() const {
    const Json& v = effective_.at("settings").at("transfer_extension");
    return v.is_string() ? v.as_string() : std::string();
}
int RelayService::policy_max_concurrent_calls() const {
    return static_cast<int>(effective_.at("settings").at("max_concurrent_calls").as_int(1));
}
int RelayService::policy_max_call_duration() const {
    return static_cast<int>(effective_.at("settings").at("max_call_duration").as_int(300));
}

void RelayService::tick(int64_t now_ms) {
    if (!enabled()) return;
    if (!started_) start(now_ms);
    if (now_ms >= next_heartbeat_ms_) do_heartbeat(now_ms);
    if (now_ms >= next_events_ms_) {
        if (effective_["relay"].at("report_enabled").as_bool(true)) {
            drain_events_now(now_ms);
        } else {
            // report_enabled=false：暂停事件投递，只按上报间隔顺延（心跳照常）
            const int interval = static_cast<int>(
                effective_["relay"].at("report_interval_seconds").as_int(baseline_report_interval_));
            next_events_ms_ =
                now_ms + apply_jitter_ms(static_cast<int64_t>(interval) * 1000, 0.2, next_rand());
        }
    }
}

bool RelayService::drain_events_now(int64_t now_ms, bool allow_immediate_repeat) {
    (void)allow_immediate_repeat;
    if (!enabled()) return false;
    if (!effective_["relay"].at("report_enabled").as_bool(true)) return false;
    if (!started_) start(now_ms);
    const std::vector<OutboxRow> rows = fetch_pending(batch_size_);
    if (rows.empty()) {
        next_events_ms_ = now_ms + events_wait_ms(
            effective_["relay"].at("report_interval_seconds").as_int(baseline_report_interval_),
            ev_failures_, false, 0.2, next_rand());
        return false;
    }
    Json body = Json::object();
    body["instance_id"] = Json(instance_id_);
    Json arr = Json::array();
    for (const auto& r : rows) {
        Json e = Json::object();
        e["event_id"] = Json(r.event_id);
        e["type"] = Json(r.type);
        e["schema_version"] = Json(r.schema_version);
        e["occurred_at"] = Json(r.occurred_at);
        Json payload;
        if (Json::parse(r.payload, payload)) {
            e["payload"] = payload;
        } else {
            e["payload"] = Json::object();
        }
        arr.push_back(e);
    }
    body["events"] = arr;

    retry_after_ev_sec_ = 0;
    const RelayHttpResponse resp =
        http_.post(join_relay_url(base_url(), "/events"), body.dump(), auth_headers());
    const int report_interval = static_cast<int>(
        effective_["relay"].at("report_interval_seconds").as_int(baseline_report_interval_));
    if (resp.status == 200) {
        std::map<std::string, EventOutcome> outcomes;
        if (!parse_events_response(resp.body, outcomes)) {
            ++ev_failures_;
            events_error_ = "bad-request";
            for (const auto& r : rows) bump_attempts(r.event_id);
            schedule_events(now_ms);
            return true;
        }
        bool all_covered = true;
        for (const auto& r : rows) {
            auto it = outcomes.find(r.event_id);
            if (it == outcomes.end()) {
                all_covered = false;
                bump_attempts(r.event_id);
                continue;
            }
            if (it->second.outcome == "rejected") {
                mark_rejected(r.event_id, it->second.reason.empty() ? "invalid-payload"
                                                                    : it->second.reason);
            } else {
                mark_sent(r.event_id, now_ms);
            }
        }
        if (!all_covered) {
            ++ev_failures_;
            events_error_ = "bad-request";
            schedule_events(now_ms);
            return true;
        }
        ev_failures_ = 0;
        events_error_.clear();
        last_events_success_at_ = now_ms;
        const bool was_full = static_cast<int>(rows.size()) >= batch_size_;
        batch_size_ = std::min(configured_batch_size_, batch_size_ * 2);
        const bool more = db_.query_int(
                              "SELECT COUNT(*) FROM relay_outbox WHERE status='pending';") > 0;
        if (was_full && more) {
            // 满批且仍有待投递 → 间隔 1 s（±抖动）继续排空
            next_events_ms_ = now_ms + events_wait_ms(report_interval, 0, true, 0.2, next_rand());
        } else {
            next_events_ms_ = now_ms + events_wait_ms(report_interval, 0, false, 0.2, next_rand());
        }
        return true;
    }
    // 非 200
    int ra = 0;
    events_error_ = pick_error(resp, ra);
    retry_after_ev_sec_ = ra;
    const int status = resp.status;
    if (status == 400 || status == 409 || status == 413 || status == 422) {
        if (rows.size() > 1) {
            batch_size_ = std::max(1, batch_size_ / 2);
            for (const auto& r : rows) bump_attempts(r.event_id);
            ++ev_failures_;
            schedule_events(now_ms, true);
            return true;
        }
        // 单条被拒 → 终态 rejected（server-refused）
        mark_rejected(rows[0].event_id, "server-refused");
        ++ev_failures_;
        schedule_events(now_ms, true);
        return true;
    }
    for (const auto& r : rows) bump_attempts(r.event_id);
    ++ev_failures_;
    schedule_events(now_ms);
    return true;
}

int RelayService::cleanup_outbox(int64_t now_ms, int retention_days, int max_pending) {
    const int64_t cutoff = now_ms - static_cast<int64_t>(retention_days) * 86400000LL;
    int removed = 0;
    // 终态行超保留期删除
    db_.exec("DELETE FROM relay_outbox WHERE status IN ('sent','rejected') AND created_at < ?;",
             {SqlValue::integer(cutoff)});
    removed += db_.changes() > 0 ? db_.changes() : 0;
    // pending 超上限驱逐最旧
    const int pending = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status = 'pending';"));
    if (pending > max_pending) {
        const int evict = pending - max_pending;
        const auto old = db_.query_rows(
            "SELECT event_id FROM relay_outbox WHERE status='pending' "
            "ORDER BY created_at ASC, rowid ASC LIMIT ?;",
            {SqlValue::integer(evict)});
        for (const SqlRow& r : old) {
            db_.exec("DELETE FROM relay_outbox WHERE event_id = ?;", {r[0]});
        }
        dropped_total_ += static_cast<int>(old.size());
        state_set("dropped_total", std::to_string(dropped_total_));
        removed += static_cast<int>(old.size());
    }
    return removed;
}

RelayStats RelayService::stats(int64_t now_ms) {
    RelayStats s;
    s.enabled = enabled();
    s.instance_id = instance_id_.empty() ? state_get("instance_id", "") : instance_id_;
    s.pending = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='pending';"));
    s.rejected = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='rejected';"));
    s.sent = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM relay_outbox WHERE status='sent';"));
    s.dropped = dropped_total_;
    const int64_t oldest = db_.query_int(
        "SELECT COALESCE(MIN(created_at), 0) FROM relay_outbox WHERE status='pending';");
    s.oldest_pending_age_s = (s.pending > 0 && oldest > 0)
                                 ? static_cast<double>(std::max<int64_t>(0, now_ms - oldest)) / 1000.0
                                 : 0.0;
    s.last_heartbeat_success_at = last_heartbeat_success_at_;
    s.last_events_success_at = last_events_success_at_;
    s.heartbeat_error = heartbeat_error_;
    s.events_error = events_error_;
    s.applied_manifest_version = applied_version_;
    s.rejected_manifest_version = rejected_version_;
    s.manifest_error = manifest_error_;
    s.heartbeat_interval_sec = effective_.is_object()
                                   ? static_cast<int>(effective_["relay"].at("heartbeat_interval_seconds").as_int(30))
                                   : 30;
    s.report_interval_sec = effective_.is_object()
                                ? static_cast<int>(effective_["relay"].at("report_interval_seconds").as_int(60))
                                : 60;
    s.report_enabled = effective_.is_object()
                           ? effective_["relay"].at("report_enabled").as_bool(true)
                           : true;
    s.batch_size = batch_size_;
    return s;
}

}  // namespace calldesk::telemetry
