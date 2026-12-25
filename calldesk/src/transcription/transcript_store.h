// SPDX-License-Identifier: GPL-3.0-or-later
// 转写与摘要存储：分段 [{t, speaker, text}]、摘要 {intent, sentiment, sentimentEnd, keyPoints, followUps, workOrders}，
// 展示层脱敏、关键词命中统计、保留期（PRD 6.6 / 7.2.4）
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/json.h"
#include "storage/database.h"

namespace calldesk {

struct TranscriptSegment {
    double t = 0.0;          // 相对通话开始的秒
    std::string speaker;     // ai | customer | agent
    std::string text;
};

struct TranscriptSummary {
    std::string intent;
    std::string sentiment;
    std::string sentiment_end;
    std::vector<std::string> key_points;
    std::vector<std::string> follow_ups;
    std::vector<std::string> work_orders;
};

struct Transcript {
    std::string recording_id;
    std::string call_record_id;
    std::vector<TranscriptSegment> segments;
    TranscriptSummary summary;
    int speaker_count = 0;
    std::string source;  // ai_ws | manual | import
    int64_t updated_at = 0;
};

// 关键词在文本中的出现次数（ASCII 大小写不敏感，中文按子串）
int count_keyword_hits(const std::string& text, const std::string& keyword);
// 导出/日志脱敏：18 位身份证、16–19 位银行卡数字串（core/format.h）以及 URL（[链接]）、电子邮箱（[邮箱]）
std::string mask_transcript_text(const std::string& text, bool mask_sensitive);
// speaker → 中文标签：AI / 客户 / 人工
std::string speaker_label(const std::string& speaker);
// 说话人人数（不同 speaker 值个数，至少 0）
int count_speakers(const std::vector<TranscriptSegment>& segments);

// 保留至日期：通话开始时间 + 留存天数；retention_days<=0（永久保留）返回 0
int64_t retention_deadline(int64_t call_started_at_ms, int retention_days);

Json segments_to_json(const std::vector<TranscriptSegment>& segments);
// 导出：TXT（标题 + [mm:ss] 说话人：文本）与 SRT 字幕（序号 / HH:MM:SS,mmm --> / 说话人：文本）
// 脱敏由 mask_sensitive 控制；空分段时分别返回标题行 / 空串
std::string format_transcript_txt(const Transcript& t, const std::string& title, bool mask_sensitive);
std::string format_transcript_srt(const Transcript& t, bool mask_sensitive);
// 秒 → SRT 时间码 "HH:MM:SS,mmm"（负值按 0）
std::string srt_timestamp(double seconds);
bool segments_from_json(const Json& j, std::vector<TranscriptSegment>& out);
Json summary_to_json(const TranscriptSummary& s);
bool summary_from_json(const Json& j, TranscriptSummary& out);

class TranscriptStore {
public:
    explicit TranscriptStore(Database& db);

    // 保存分段与摘要（覆盖）；source 为空时保留原值；同步更新 call_records.transcript_status='done'
    bool save(const Transcript& t, std::string* error = nullptr);
    bool load(const std::string& recording_id, Transcript& out);
    bool load_by_call_record(const std::string& call_record_id, Transcript& out);
    bool exists(const std::string& recording_id);
    bool remove(const std::string& recording_id);

    // 更新 call_records.transcript_status（none | processing | done | failed）
    bool set_status(const std::string& call_record_id, const std::string& status);
    // 关键词搜索：返回 recording_id 列表（命中转写全文或摘要）
    std::vector<std::string> search_recordings(const std::string& keyword, int limit = 50);

private:
    Database& db_;
};

}  // namespace calldesk
