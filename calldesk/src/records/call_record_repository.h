// SPDX-License-Identifier: GPL-3.0-or-later
// 通话记录仓库：筛选/搜索/时间范围/分页/今日统计/CSV 导出（防公式注入）/崩溃恢复（PRD 6.5 / 7.8.2）
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/call_types.h"
#include "records/call_record.h"
#include "storage/database.h"

namespace calldesk {

struct CallRecordQuery {
    std::string filter = "all";  // all | in | out | missed | ai
    std::string search;          // 匹配联系人姓名 / 号码 / 通话 ID
    int64_t from_ms = 0;         // 0 = 不限
    int64_t to_ms = 0;           // 0 = 不限
    int limit = 50;
    int offset = 0;
    bool descending = true;
};

struct TodayStats {
    int outbound_count = 0;      // 今日外呼次数
    int connected_count = 0;     // 今日外呼接通数
    int answer_rate_percent = 0; // 接通率（无外呼为 0）
    int avg_duration_sec = 0;    // 接通通话平均时长
};

class CallRecordRepository {
public:
    explicit CallRecordRepository(Database& db);

    bool insert(const CallRecord& r, std::string* error = nullptr);
    bool update(const CallRecord& r, std::string* error = nullptr);
    bool get(const std::string& id, CallRecord& out);
    bool get_by_call_id(const std::string& sip_call_id, CallRecord& out);

    std::vector<CallRecord> list(const CallRecordQuery& q);
    int count(const CallRecordQuery& q);
    // 某号码的历史记录数（用于来电"第 N 次来电"）
    int count_by_number(const std::string& number);
    std::vector<CallRecord> recent(int limit);
    TodayStats stats_today(int64_t now_ms);

    bool update_transcript_status(const std::string& id, const std::string& status);
    bool update_mail_status(const std::string& id, const std::string& status);
    bool attach_recording(const std::string& id, const std::string& recording_id);

    // 启动时把遗留 in_progress（ended_at = 0）定稿为 interrupted / process_restart
    int recover_interrupted();

    // CSV（UTF-8 BOM；表头见 PRD 6.5；对 = + - @ 开头单元格加 ' 防公式注入）
    static std::string to_csv(const std::vector<CallRecord>& rows, bool mask_numbers);
    static std::string csv_safe(const std::string& cell);

private:
    static CallRecord row_to_record(const SqlRow& row);
    std::string build_where(const CallRecordQuery& q, SqlParams& params) const;
    static std::string result_label(const std::string& result);
    static std::string transcript_label(const std::string& status);
    static std::string fmt_time_local(int64_t ms);

    Database& db_;
};

}  // namespace calldesk
