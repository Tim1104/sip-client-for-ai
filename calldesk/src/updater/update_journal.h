// SPDX-License-Identifier: GPL-3.0-or-later
// 更新器持久化 journal（独立 SQLite，先写意图再产生副作用；重启恢复与终态报告去重）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "storage/database.h"

namespace calldesk::updater {

struct JournalTask {
    std::string id;
    std::string task_json;
    std::string state;          // claiming / prepared / downloading / draining / installing / verifying / rolling_back / 终态
    bool accepted = false;
    std::string previous;       // 上一稳定 release JSON
    std::string candidate;      // 候选 release JSON
    std::string reason;         // 终态/失败原因码
    std::string report;         // 待确认的上报 state
    std::string report_reason;  // 待确认上报的 reason_code
    bool pending = false;
    int64_t updated_at = 0;
};

class UpdateJournal {
public:
    UpdateJournal() = default;
    ~UpdateJournal();
    UpdateJournal(const UpdateJournal&) = delete;
    UpdateJournal& operator=(const UpdateJournal&) = delete;

    bool open(const std::string& path, std::string* error = nullptr);
    void close();
    bool is_open() const { return db_.is_open(); }

    bool get(const std::string& task_id, JournalTask* out);
    // 未终结任务（含 recovery_failed 阻塞）；无则返回 false
    bool active(JournalTask* out);
    std::vector<JournalTask> pending_reports();

    void set_stable_if_absent(const std::string& release_json);
    void set_stable(const std::string& release_json);
    std::string stable_release();

    // 领取任务：先持久化 claim（state=claiming），再允许网络上报 accepted
    void claim(const std::string& task_id, const std::string& task_json, int64_t now_ms);
    void mark_accepted(const std::string& task_id, int64_t now_ms);
    // 记录下一状态意图；report 非空时同时登记待确认上报
    void transition(const std::string& task_id, const std::string& state, const std::string& reason,
                    const std::string& report, const std::string& report_reason,
                    int64_t now_ms, const std::string& previous = std::string(),
                    const std::string& candidate = std::string());
    // 成功提交：稳定身份与 succeeded 终态上报原子写入
    void commit(const std::string& task_id, const std::string& release_json, int64_t now_ms);
    void acknowledge(const std::string& task_id, const std::string& state,
                     const std::string& reason_code);

private:
    bool exists_row(const std::string& task_id);
    Database db_;
};

}  // namespace calldesk::updater
