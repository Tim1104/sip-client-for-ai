// SPDX-License-Identifier: GPL-3.0-or-later
// 录音库：录音记录落库、列表筛选（含转写全文关键词）、汇总统计、留存到期移入回收站与 7 天后物理删除
// （PRD 6.6 / 7.2.3）
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "media/recording_manager.h"
#include "storage/database.h"

namespace calldesk {

struct RecordingRow {
    std::string id;              // rec-YYYYMMDD-HHMM-NN
    std::string call_record_id;
    std::string call_id;
    std::string file_name;
    std::string file_path;
    std::string format = "wav";
    int sample_rate = 16000;
    int channels = 2;
    int64_t size_bytes = 0;
    int duration_sec = 0;
    int64_t retention_until = 0;  // 0 = 长期保存
    int64_t deleted_at = 0;       // 0 = 未删除（在回收站中则非 0）
    int64_t created_at = 0;
    // 关联通话记录（列表展示用）
    std::string contact_name;
    std::string number;
    std::string direction;
    std::string result;
    std::string account_id;
    bool ai_involved = false;
    std::string transcript_status = "none";
    int64_t started_at = 0;
    std::string transcript_text;  // search 时填充（匹配关键词用）
};

struct RecordingQuery {
    std::string search;       // 联系人姓名 / 号码 / 转写全文关键词
    std::string direction;    // "" = 全部，in / out
    std::string transcript;   // "" = 全部，done / pending（含 none+processing+failed）
    std::string account_id;   // "" = 全部
    int ai_filter = -1;       // -1 = 全部，0 = 仅人工，1 = 仅 AI
    int64_t from_ms = 0;
    int64_t to_ms = 0;
    bool trash_only = false;  // 只看回收站
    int limit = 50;
    int offset = 0;
};

struct RecordingStats {
    int month_count = 0;           // 当月（自然月）有录音的通话数
    int transcript_due = 0;        // 应转写（有录音且非内线）
    int transcript_done = 0;       // 已转写
    int transcript_done_percent = 0;
    uint64_t storage_bytes = 0;    // 录音目录实际大小
    int retention_days = 180;      // 0 = 永久保留
};

struct RetentionReport {
    std::vector<std::string> moved_to_trash;  // 移入回收站的录音编号
    std::vector<std::string> purged;          // 物理删除的录音编号
    int failed = 0;
};

class RecordingRepository {
public:
    explicit RecordingRepository(Database& db);

    // 录音结束落库并回填 call_records.recording_id / recording.retention_until
    bool insert(const media::FinishedRecording& rec, int64_t retention_until, int64_t now_ms,
                std::string* error = nullptr);
    bool get(const std::string& id, RecordingRow& out);
    std::vector<RecordingRow> list(const RecordingQuery& q);
    int count(const RecordingQuery& q);
    // 崩溃恢复时补登记的录音（.part 修复后）
    bool insert_recovered(const media::RecoveredRecording& rec, int64_t now_ms,
                          std::string* error = nullptr);

    // 汇总统计（storage_bytes 由录音目录实际扫描得到；month_count 基于数据库自然月）
    RecordingStats stats(int64_t now_ms, int retention_days, uint64_t storage_bytes);

    // 每日 03:00 留存任务：到期且未删除 → 移入回收站；回收站超过 7 天 → 物理删除
    // trash_dir 默认为录音目录下 .trash/；文件移动失败计入 failed 且不改数据库
    RetentionReport run_retention(int64_t now_ms, const std::string& trash_dir, int trash_keep_days = 7);
    // 从回收站恢复（7 天内）
    bool restore_from_trash(const std::string& id, const std::string& trash_dir);
    // 立即物理删除（含文件）
    bool purge_now(const std::string& id, const std::string& trash_dir);
    // 回收站目录路径
    static std::string default_trash_dir(const std::string& recordings_dir);

private:
    static RecordingRow row_to_recording(const SqlRow& row, int base_index);

    Database& db_;
};

}  // namespace calldesk
