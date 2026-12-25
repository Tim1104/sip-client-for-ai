// SPDX-License-Identifier: GPL-3.0-or-later
// 任务制更新引擎（PRD 7.6）：轮询任务 → accepted 确认 → 下载校验 → drain → install → verify → 提交/回滚；
// 独立 journal 先写意图，重启可恢复；平台动作抽象为 IUpdatePlatform（测试用 Mock）。
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "telemetry/relay_service.h"
#include "updater/update_journal.h"
#include "updater/update_protocol.h"

namespace calldesk::updater {

struct UpdateConfig {
    std::string base_url;
    std::string token;
    std::string platform = "macos";      // windows / macos / linux
    std::string architecture = "arm64";  // x64 / arm64 / amd64
    std::string app_version = "1.0.0";
    std::string artifact_dir;
    std::string journal_path;  // 空则 artifact_dir/updater-journal.sqlite
    int poll_interval_sec = 300;  // Q42 默认每 5 分钟
    int drain_timeout_sec = 120;
};

// 排空控制与运行态（由主程序 / 通话控制实现）
class IUpdateHost {
public:
    virtual ~IUpdateHost() = default;
    virtual bool pause_accepting() = 0;  // drain：暂停接纳新通话
    virtual int active_calls() = 0;      // 在途通话数
    virtual bool resume_accepting() = 0; // resume：恢复接听
};

class MockUpdateHost : public IUpdateHost {
public:
    bool pause_ok = true;
    bool resume_ok = true;
    int active = 0;
    bool accepting = true;
    int pause_calls = 0;
    int resume_calls = 0;

    bool pause_accepting() override {
        ++pause_calls;
        if (!pause_ok) return false;
        accepting = false;
        return true;
    }
    int active_calls() override { return active; }
    bool resume_accepting() override {
        ++resume_calls;
        if (!resume_ok) return false;
        accepting = true;
        return true;
    }
};

// 平台安装/验证/回滚（Mock 供单测；真实平台实现后续按平台补充）
class IUpdatePlatform {
public:
    virtual ~IUpdatePlatform() = default;
    // 当前运行的发布身份（JSON 字符串）
    virtual std::string current_release() = 0;
    // 校验并准备候选（staging）；candidate_release 记录候选身份
    virtual bool prepare(const UpdateTask& task, const std::string& artifact_path,
                         std::string* candidate_release, std::string* fail_reason) = 0;
    virtual bool install(const UpdateTask& task, const std::string& candidate_release,
                         std::string* fail_reason) = 0;
    virtual bool verify(const UpdateTask& task, const std::string& candidate_release,
                        std::string* fail_reason) = 0;
    virtual bool restore(const std::string& previous_release, std::string* fail_reason) = 0;
};

class MockUpdatePlatform : public IUpdatePlatform {
public:
    bool fail_prepare = false;
    bool fail_install = false;
    bool fail_verify = false;
    bool fail_restore = false;
    std::string running;
    std::string last_artifact_path;
    int prepare_calls = 0;
    int install_calls = 0;
    int verify_calls = 0;
    int restore_calls = 0;

    MockUpdatePlatform() {
        running = R"({"version":"1.0.0","identity":"install-0"})";
    }
    std::string current_release() override { return running; }
    bool prepare(const UpdateTask& task, const std::string& artifact_path,
                 std::string* candidate_release, std::string* fail_reason) override {
        ++prepare_calls;
        last_artifact_path = artifact_path;
        if (fail_prepare) {
            if (fail_reason) *fail_reason = "prepare_failed";
            return false;
        }
        if (candidate_release) {
            *candidate_release = std::string("{\"version\":\"") + task.target_version +
                                 "\",\"identity\":\"candidate-" + task.task_id + "\"}";
        }
        return true;
    }
    bool install(const UpdateTask& task, const std::string& candidate_release,
                 std::string* fail_reason) override {
        ++install_calls;
        (void)task;
        if (fail_install) {
            if (fail_reason) *fail_reason = "install_failed";
            return false;
        }
        running = candidate_release;
        return true;
    }
    bool verify(const UpdateTask& task, const std::string& candidate_release,
                std::string* fail_reason) override {
        ++verify_calls;
        (void)task;
        if (fail_verify) {
            if (fail_reason) *fail_reason = "verify_failed";
            return false;
        }
        return running == candidate_release;
    }
    bool restore(const std::string& previous_release, std::string* fail_reason) override {
        ++restore_calls;
        if (fail_restore) {
            if (fail_reason) *fail_reason = "restore_failed";
            return false;
        }
        running = previous_release;
        return true;
    }
};

struct UpdateStats {
    bool initialized = false;
    std::string state;  // 活动任务当前状态；无活动任务为空
    std::string active_task_id;
    std::string target_version;
    std::string last_reason;
    std::string last_error;  // network|timeout|unauthorized|bad-request|server-refused|rate-limited|http-5xx|task-expired|duplicate-task|""
    bool has_pending_report = false;
    int pending_reports = 0;
    int64_t next_poll_at_ms = 0;
    int64_t last_poll_at_ms = 0;
    bool last_check_no_task = false;
};

class UpdateEngine {
public:
    UpdateEngine(UpdateConfig config, telemetry::IRelayHttp& http, IUpdateHost& host,
                 IUpdatePlatform& platform);

    // 打开独立 journal、记录稳定基线、执行重启恢复（在首次联网前）
    bool initialize(int64_t now_ms, std::string* error = nullptr);
    // 主循环驱动：补发待确认上报 → 推进活动任务 → 到点轮询
    void tick(int64_t now_ms);
    // 手动立即检查（待确认上报优先补发）
    bool check_now(int64_t now_ms);
    UpdateStats stats(int64_t now_ms);

    const UpdateConfig& config() const { return cfg_; }
    void set_poll_interval_sec(int sec) { if (sec > 0) cfg_.poll_interval_sec = sec; }

private:
    bool flush_reports(int64_t now_ms);
    void poll(int64_t now_ms);
    void execute_prepared(int64_t now_ms);
    void continue_draining(const JournalTask& row, int64_t now_ms);
    void fail_active(const JournalTask& row, const std::string& reason, int64_t now_ms);
    void rollback(const JournalTask& row, const std::string& reason, int64_t now_ms);
    bool download_artifact(const UpdateTask& task, std::string* path, std::string* fail_reason);
    void recover(int64_t now_ms);
    std::map<std::string, std::string> auth_headers(bool with_content_type) const;
    static std::string status_error(int status, const std::string& err);

    UpdateConfig cfg_;
    telemetry::IRelayHttp& http_;
    IUpdateHost& host_;
    IUpdatePlatform& platform_;
    UpdateJournal journal_;

    bool initialized_ = false;
    bool drain_paused_ = false;
    int64_t next_poll_at_ms_ = 0;
    int64_t last_poll_at_ms_ = 0;
    int64_t drain_deadline_ms_ = 0;
    bool last_check_no_task_ = false;
    std::string last_error_;
    std::string last_reason_;
};

}  // namespace calldesk::updater
