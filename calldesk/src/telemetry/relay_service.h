// SPDX-License-Identifier: GPL-3.0-or-later
// 遥测服务（PRD 7.4）：心跳循环、事件 outbox（至少一次投递、退避/抖动、429 Retry-After、批大小调整、
// 保留期清理与满额驱逐）、manifest 拉取/整份校验/持久化/应用（19+3 键）。网络层抽象为 IRelayHttp，测试用 MockRelayHttp。
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "core/json.h"
#include "core/time_util.h"
#include "records/call_record.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"
#include "telemetry/telemetry_protocol.h"

namespace calldesk::telemetry {

struct RelayHttpResponse {
    int status = 0;          // 0 = 网络错误/超时
    std::string body;
    std::string error;       // "" | network | timeout
    std::string retry_after; // Retry-After 原始头（数字秒）
};

class IRelayHttp {
public:
    virtual ~IRelayHttp() = default;
    virtual RelayHttpResponse post(const std::string& url, const std::string& body,
                                   const std::map<std::string, std::string>& headers) = 0;
    virtual RelayHttpResponse get(const std::string& url,
                                  const std::map<std::string, std::string>& headers) = 0;
};

struct RelayRequestLog {
    std::string method;
    std::string url;
    std::string body;
    std::map<std::string, std::string> headers;
};

// 测试 / 演示用 Mock：记录请求并按 handler 返回响应（默认 200 空对象）
class MockRelayHttp : public IRelayHttp {
public:
    std::function<RelayHttpResponse(const std::string& method, const std::string& url,
                                    const std::string& body)>
        handler;
    std::vector<RelayRequestLog> requests;

    RelayHttpResponse post(const std::string& url, const std::string& body,
                           const std::map<std::string, std::string>& headers) override {
        requests.push_back({"POST", url, body, headers});
        if (handler) return handler("POST", url, body);
        RelayHttpResponse r;
        r.status = 200;
        r.body = "{}";
        return r;
    }
    RelayHttpResponse get(const std::string& url,
                          const std::map<std::string, std::string>& headers) override {
        requests.push_back({"GET", url, "", headers});
        if (handler) return handler("GET", url, "");
        RelayHttpResponse r;
        r.status = 200;
        r.body = "{}";
        return r;
    }
    int count(const std::string& method, const std::string& url_suffix) const {
        int n = 0;
        for (const auto& q : requests) {
            if (q.method == method) {
                if (q.url.size() >= url_suffix.size() &&
                    q.url.compare(q.url.size() - url_suffix.size(), url_suffix.size(), url_suffix) == 0) {
                    ++n;
                }
            }
        }
        return n;
    }
};

struct RelayRuntimeInfo {
    std::string app_version;
    std::string platform;         // darwin / win32 / linux
    std::string arch;             // arm64 / x64
    std::string runtime_release;  // 运行时版本
    std::string runtime_revision;
};

struct RelayStats {
    bool enabled = false;
    std::string instance_id;
    int pending = 0;
    int rejected = 0;
    int dropped = 0;
    int sent = 0;
    double oldest_pending_age_s = 0.0;
    int64_t last_heartbeat_success_at = 0;
    int64_t last_events_success_at = 0;
    std::string heartbeat_error;   // network|timeout|unauthorized|bad-request|rate-limited|http-5xx|""
    std::string events_error;
    int applied_manifest_version = 0;
    int rejected_manifest_version = -1;
    std::string manifest_error;
    int heartbeat_interval_sec = 30;
    int report_interval_sec = 60;
    bool report_enabled = true;
    int batch_size = 100;
};

class RelayService {
public:
    RelayService(Database& db, SettingsStore& settings, Keychain& keychain, IRelayHttp& http,
                 Clock& clock, RelayRuntimeInfo runtime);
    ~RelayService() = default;

    // 首次启动：生成/读取 instance_id（relay_state），恢复 last-good manifest，初始化定时器
    void start(int64_t now_ms);
    void shutdown();

    bool enabled() const;
    std::string base_url() const;

    // 事件入队（遥测关闭时不产生新事件）
    bool emit_call_record(const CallRecord& rec, const std::string& agent_id, int64_t now_ms);
    // deployment.state：同哈希且为 pending/sent 时不重复新建
    bool emit_deployment_state(const DeploymentBaseline& baseline, int64_t now_ms);

    // 主循环驱动：到点发心跳 / 投递事件
    void tick(int64_t now_ms);
    // 立即执行一次心跳（手动「测试连接」/测试用）
    bool heartbeat_now(int64_t now_ms);
    // 立即投递一批事件（返回是否成功发送出请求；无待投递返回 false）
    bool drain_events_now(int64_t now_ms, bool allow_immediate_repeat = false);

    // 清理 outbox：终态超 30 天删除；pending 超上限驱逐最旧
    int cleanup_outbox(int64_t now_ms, int retention_days = 30, int max_pending = 50000);

    RelayStats stats(int64_t now_ms);

    // manifest 生效后的策略（供 AI 控制器 / 呼叫控制读取）
    int policy_min_len() const;
    int policy_max_len() const;
    std::string policy_allowed_ranges() const;
    std::string policy_blocked_ranges() const;
    std::string policy_transfer_extension() const;
    int policy_max_concurrent_calls() const;
    int policy_max_call_duration() const;
    const Json& effective_manifest() const { return effective_; }
    const RelayRuntimeInfo& runtime() const { return runtime_; }

    // 测试可注入抖动 rand01 ∈ [0,1)
    void set_jitter_rand01(double v) { fixed_rand01_ = v; has_fixed_rand_ = true; }
    // 心跳中的 sip 运行态提供者（注册状态 / 活动通话数）
    void set_activity_providers(std::function<bool()> registered, std::function<int()> active_calls) {
        sip_registered_fn_ = std::move(registered);
        active_calls_fn_ = std::move(active_calls);
    }

private:
    struct OutboxRow {
        std::string event_id;
        std::string type;
        int schema_version = 1;
        std::string occurred_at;
        std::string payload;
        int attempts = 0;
    };

    std::map<std::string, std::string> auth_headers() const;
    void schedule_heartbeat(int64_t now);
    void schedule_events(int64_t now, bool refused_multi = false);
    void do_heartbeat(int64_t now);
    void fetch_manifest(int expected_version);
    bool apply_manifest_document(const Json& doc, std::string* error_code);
    void load_persisted_state();
    void persist_state();
    void persist_effective_json();
    std::string state_get(const std::string& key, const std::string& def = "");
    void state_set(const std::string& key, const std::string& value);
    std::vector<OutboxRow> fetch_pending(int limit);
    void mark_sent(const std::string& event_id, int64_t now);
    void mark_rejected(const std::string& event_id, const std::string& reason);
    void bump_attempts(const std::string& event_id);
    double next_rand();
    std::string pick_error(const RelayHttpResponse& r, int& retry_after_sec);

    Database& db_;
    SettingsStore& settings_;
    Keychain& keychain_;
    IRelayHttp& http_;
    Clock& clock_;
    RelayRuntimeInfo runtime_;

    bool started_ = false;
    bool has_fixed_rand_ = false;
    double fixed_rand01_ = 0.5;
    std::mt19937 rng_{20261225};

    std::string instance_id_;
    int64_t started_at_ms_ = 0;
    int64_t next_heartbeat_ms_ = 0;
    int64_t next_events_ms_ = 0;
    int64_t last_heartbeat_success_at_ = 0;
    int64_t last_events_success_at_ = 0;
    std::string heartbeat_error_;
    std::string events_error_;
    int hb_failures_ = 0;
    int ev_failures_ = 0;
    int retry_after_hb_sec_ = 0;
    int retry_after_ev_sec_ = 0;
    std::function<bool()> sip_registered_fn_;
    std::function<int()> active_calls_fn_;
    int configured_batch_size_ = 100;
    int batch_size_ = 100;
    int dropped_total_ = 0;

    int applied_version_ = 0;
    int rejected_version_ = -1;
    std::string manifest_error_;
    Json effective_ = Json::object();
    // manifest 覆盖前的本地启动基线（缺失键恢复到这里）
    std::string baseline_agent_id_;
    int baseline_hb_interval_ = 30;
    int baseline_report_interval_ = 60;
};

}  // namespace calldesk::telemetry
