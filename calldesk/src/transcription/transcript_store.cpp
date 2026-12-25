// SPDX-License-Identifier: GPL-3.0-or-later
#include "transcription/transcript_store.h"

#include <algorithm>
#include <cctype>
#include <set>

#include "core/format.h"
#include "core/time_util.h"

namespace calldesk {

namespace {

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::vector<std::string> json_string_array(const Json& j, const char* key) {
    std::vector<std::string> out;
    if (!j.is_object()) return out;
    const Json* v = j.find(key);
    if (!v || !v->is_array()) return out;
    for (const Json& item : v->items()) {
        if (item.is_string()) out.push_back(item.as_string());
    }
    return out;
}

Json string_array_json(const std::vector<std::string>& items) {
    Json arr = Json::array();
    for (const auto& s : items) arr.push_back(Json(s));
    return arr;
}

}  // namespace

int count_keyword_hits(const std::string& text, const std::string& keyword) {
    if (keyword.empty() || text.empty()) return 0;
    const std::string hay = lower_ascii(text);
    const std::string needle = lower_ascii(keyword);
    int hits = 0;
    size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string::npos) {
        ++hits;
        pos += needle.size();
    }
    return hits;
}

std::string mask_transcript_text(const std::string& text, bool mask_sensitive) {
    if (!mask_sensitive) return text;
    return mask_sensitive_text(text);
}

std::string speaker_label(const std::string& speaker) {
    if (speaker == "ai") return "AI";
    if (speaker == "customer") return "客户";
    if (speaker == "agent") return "人工";
    return speaker;
}

int count_speakers(const std::vector<TranscriptSegment>& segments) {
    std::set<std::string> names;
    for (const auto& s : segments) {
        if (!s.speaker.empty()) names.insert(s.speaker);
    }
    return static_cast<int>(names.size());
}

int64_t retention_deadline(int64_t call_started_at_ms, int retention_days) {
    if (retention_days <= 0 || call_started_at_ms <= 0) return 0;
    return add_days(call_started_at_ms, retention_days);
}

Json segments_to_json(const std::vector<TranscriptSegment>& segments) {
    Json arr = Json::array();
    for (const auto& s : segments) {
        Json o = Json::object();
        o["t"] = Json(s.t);
        o["speaker"] = Json(s.speaker);
        o["text"] = Json(s.text);
        arr.push_back(o);
    }
    return arr;
}

bool segments_from_json(const Json& j, std::vector<TranscriptSegment>& out) {
    out.clear();
    if (!j.is_array()) return false;
    for (const Json& item : j.items()) {
        if (!item.is_object()) continue;
        TranscriptSegment s;
        if (const Json* t = item.find("t")) {
            if (t->is_number()) s.t = t->as_number();
        }
        if (const Json* sp = item.find("speaker"); sp && sp->is_string()) s.speaker = sp->as_string();
        if (const Json* tx = item.find("text"); tx && tx->is_string()) s.text = tx->as_string();
        out.push_back(s);
    }
    return true;
}

Json summary_to_json(const TranscriptSummary& s) {
    Json o = Json::object();
    o["intent"] = Json(s.intent);
    o["sentiment"] = Json(s.sentiment);
    o["sentimentEnd"] = Json(s.sentiment_end);
    o["keyPoints"] = string_array_json(s.key_points);
    o["followUps"] = string_array_json(s.follow_ups);
    o["workOrders"] = string_array_json(s.work_orders);
    return o;
}

bool summary_from_json(const Json& j, TranscriptSummary& out) {
    if (!j.is_object()) return false;
    auto str = [&j](const char* k) {
        const Json* v = j.find(k);
        return (v && v->is_string()) ? v->as_string() : std::string();
    };
    out.intent = str("intent");
    out.sentiment = str("sentiment");
    out.sentiment_end = str("sentimentEnd");
    out.key_points = json_string_array(j, "keyPoints");
    out.follow_ups = json_string_array(j, "followUps");
    out.work_orders = json_string_array(j, "workOrders");
    return true;
}

TranscriptStore::TranscriptStore(Database& db) : db_(db) {}

bool TranscriptStore::save(const Transcript& t, std::string* error) {
    if (t.recording_id.empty()) {
        if (error) *error = "缺少录音编号";
        return false;
    }
    std::string source = t.source;
    if (source.empty()) {
        const auto existing = db_.query_rows(
            "SELECT source FROM transcripts WHERE recording_id = ?;",
            {SqlValue::text(t.recording_id)});
        if (!existing.empty()) source = existing[0][0].as_text();
        if (source.empty()) source = "ai_ws";
    }
    const int speakers = count_speakers(t.segments);
    bool ok = db_.exec(
        "INSERT OR REPLACE INTO transcripts(recording_id, call_record_id, segments, summary, "
        "speaker_count, source, updated_at) VALUES(?,?,?,?,?,?,?);",
        {SqlValue::text(t.recording_id), SqlValue::text(t.call_record_id),
         SqlValue::text(segments_to_json(t.segments).dump()),
         SqlValue::text(summary_to_json(t.summary).dump()), SqlValue::integer(speakers),
         SqlValue::text(source), SqlValue::integer(t.updated_at)},
        error);
    if (!ok) return false;
    if (!t.call_record_id.empty()) {
        ok = db_.exec("UPDATE call_records SET transcript_status = 'done' WHERE id = ?;",
                      {SqlValue::text(t.call_record_id)}, error);
    }
    return ok;
}

bool TranscriptStore::load(const std::string& recording_id, Transcript& out) {
    const auto rows = db_.query_rows(
        "SELECT recording_id, call_record_id, segments, summary, speaker_count, source, updated_at "
        "FROM transcripts WHERE recording_id = ?;",
        {SqlValue::text(recording_id)});
    if (rows.empty()) return false;
    const SqlRow& r = rows[0];
    out.recording_id = r[0].as_text();
    out.call_record_id = r[1].as_text();
    Json j;
    if (Json::parse(r[2].as_text(), j)) segments_from_json(j, out.segments);
    Json s;
    if (Json::parse(r[3].as_text(), s)) summary_from_json(s, out.summary);
    out.speaker_count = static_cast<int>(r[4].as_int());
    out.source = r[5].as_text();
    out.updated_at = r[6].as_int();
    return true;
}

bool TranscriptStore::load_by_call_record(const std::string& call_record_id, Transcript& out) {
    const auto rows = db_.query_rows(
        "SELECT recording_id FROM transcripts WHERE call_record_id = ? LIMIT 1;",
        {SqlValue::text(call_record_id)});
    if (rows.empty()) return false;
    return load(rows[0][0].as_text(), out);
}

bool TranscriptStore::exists(const std::string& recording_id) {
    return db_.query_int("SELECT COUNT(*) FROM transcripts WHERE recording_id = ?;",
                         {SqlValue::text(recording_id)}) > 0;
}

bool TranscriptStore::remove(const std::string& recording_id) {
    return db_.exec("DELETE FROM transcripts WHERE recording_id = ?;",
                    {SqlValue::text(recording_id)});
}

bool TranscriptStore::set_status(const std::string& call_record_id, const std::string& status) {
    return db_.exec("UPDATE call_records SET transcript_status = ? WHERE id = ?;",
                    {SqlValue::text(status), SqlValue::text(call_record_id)});
}

std::vector<std::string> TranscriptStore::search_recordings(const std::string& keyword, int limit) {
    std::vector<std::string> out;
    if (keyword.empty()) return out;
    // 先做 SQL LIKE 粗筛（转写全文、摘要），再在内存中做大小写不敏感精确统计
    std::string escaped;
    for (char c : keyword) {
        if (c == '%' || c == '_' || c == '\\') escaped.push_back('\\');
        escaped.push_back(c);
    }
    const std::string like = "%" + escaped + "%";
    const auto rows = db_.query_rows(
        "SELECT recording_id, segments, summary FROM transcripts "
        "WHERE segments LIKE ? ESCAPE '\\' OR summary LIKE ? ESCAPE '\\' LIMIT ?;",
        {SqlValue::text(like), SqlValue::text(like), SqlValue::integer(limit * 4)});
    for (const SqlRow& r : rows) {
        Json j;
        if (!Json::parse(r[1].as_text(), j)) continue;
        std::vector<TranscriptSegment> segs;
        segments_from_json(j, segs);
        bool hit = false;
        for (const auto& s : segs) {
            if (count_keyword_hits(s.text, keyword) > 0) {
                hit = true;
                break;
            }
        }
        if (!hit) {
            Json sj;
            if (Json::parse(r[2].as_text(), sj)) {
                TranscriptSummary sum;
                summary_from_json(sj, sum);
                std::vector<std::string> all = {sum.intent, sum.sentiment, sum.sentiment_end};
                all.insert(all.end(), sum.key_points.begin(), sum.key_points.end());
                all.insert(all.end(), sum.follow_ups.begin(), sum.follow_ups.end());
                all.insert(all.end(), sum.work_orders.begin(), sum.work_orders.end());
                for (const auto& t : all) {
                    if (count_keyword_hits(t, keyword) > 0) {
                        hit = true;
                        break;
                    }
                }
            }
        }
        if (hit) out.push_back(r[0].as_text());
        if (static_cast<int>(out.size()) >= limit) break;
    }
    return out;
}

}  // namespace calldesk
