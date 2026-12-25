// SPDX-License-Identifier: GPL-3.0-or-later
// 遥测协议 sip-relay（PRD 7.4）：URL 拼装、退避/抖动、心跳体、事件体与响应解析、call.record payload、
// deployment.state 基线与去重哈希、manifest 19+3 键整份校验（任一键非法 → 整份拒绝）
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/json.h"
#include "records/call_record.h"

namespace calldesk::telemetry {

// ---- 节奏（PRD 7.4.2 / 7.4.3 / timing.py）----
// backoff(n) = min(5 * 2^(n-1), 300) 秒，n>=1（n<=0 返回 0）
int backoff_seconds(int failures);
// 均匀抖动：factor ∈ [0, 0.5]，rand01 ∈ [0,1)；返回 ms（下限 1000 ms）
int64_t apply_jitter_ms(int64_t base_ms, double factor, double rand01);
// 心跳等待：无失败 → interval*(1±jitter)；有失败 → max(interval, backoff(n))*(1±jitter)；下限 1 s
int64_t heartbeat_wait_ms(int interval_sec, int consecutive_failures, double jitter, double rand01);
// 事件投递等待：满批 → 1 s(±jitter)；否则 report_interval 或退避
int64_t events_wait_ms(int report_interval_sec, int consecutive_failures, bool batch_full,
                       double jitter, double rand01);

// base 自动拼接子路径（base 末尾斜杠归一）
std::string join_relay_url(const std::string& base, const std::string& path);

// ---- 心跳 ----
struct HeartbeatInput {
    std::string instance_id;
    int64_t sent_at_ms = 0;
    int64_t started_at_ms = 0;
    std::string app_version;
    std::string platform;
    std::string arch;
    std::string runtime_release;
    std::string runtime_revision;
    bool sip_registered = false;
    int active_calls = 0;
    bool outbox_available = true;
    int outbox_pending = 0;
    double oldest_pending_age_s = 0.0;
    int outbox_rejected = 0;
    int dropped = 0;
    int write_errors = 0;
    int64_t last_success_at_ms = 0;  // 0 → null
    std::string last_error;          // 空 → null
    int applied_version = -1;        // <0 → null
    int rejected_version = -1;       // <0 → null
    std::string manifest_error;      // 空 → null
    int heartbeat_interval_seconds = 30;
    int report_interval_seconds = 60;
    bool report_enabled = true;
};
Json build_heartbeat_body(const HeartbeatInput& in);
// 解析 {"manifest_version": 15}；无版本返回 true 且 *manifest_version = -1；结构非法返回 false
bool parse_heartbeat_response(const std::string& body, int* manifest_version);

// ---- 事件 ----
struct OutboxEvent {
    std::string event_id;
    std::string type;  // call.record | deployment.state
    int schema_version = 1;
    int64_t occurred_at_ms = 0;
    Json payload = Json::object();
};
Json build_events_body(const std::string& instance_id, const std::vector<OutboxEvent>& events);

struct EventOutcome {
    std::string outcome;  // accepted | duplicate | rejected
    std::string reason;   // rejected 时的原因码
};
// 解析 {"results":[{event_id, outcome, reason?}]}；结构非法返回 false
bool parse_events_response(const std::string& body, std::map<std::string, EventOutcome>& out);

// ---- call.record payload（7.4.3）----
Json build_call_record_payload(const CallRecord& r, const std::string& agent_id);
Json build_transfer_payload(const CallRecord& r);

// ---- deployment.state（7.4.3）----
struct DeploymentBaseline {
    std::string app_version;
    std::string runtime_release;
    std::string runtime_revision;
    std::string platform;  // "darwin/arm64"
    bool provider_api_available = false;
    Json settings_baseline = Json::object();  // 19 键
    Json relay_baseline = Json::object();     // 3 键
};
// 19 键启动基线（pipecat_agent_id 取本地 ai.agent_id；未设置项为 null）
Json default_settings_baseline(const std::string& local_agent_id);
Json relay_baseline(int heartbeat_interval_sec, int report_interval_sec, bool report_enabled);
Json build_deployment_state_payload(const DeploymentBaseline& b);
// 规范化 JSON 的 SHA-256（去重）
std::string deployment_state_hash(const Json& payload);

// ---- manifest（7.4.4）----
struct ManifestOverrides {
    int version = 0;
    Json settings = Json::object();  // 仅含文档中出现的键（已规范化；null 保留）
    Json relay = Json::object();
    std::vector<std::string> unknown_keys;  // 未知键仅告警忽略
};
// 校验整份文档；失败时 *error_code = invalid-manifest / invalid-value:<key>
bool validate_manifest(const Json& doc, ManifestOverrides* out, std::string* error_code);
// 解析 "a-b,c" 区间列表并判断 ext 是否命中（供 Client Tools 转接分机策略使用）
bool extension_in_ranges(const std::string& ranges, const std::string& ext);

}  // namespace calldesk::telemetry
