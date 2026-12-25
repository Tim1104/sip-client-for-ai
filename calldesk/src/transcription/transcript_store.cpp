// SPDX-License-Identifier: GPL-3.0-or-later
#include "transcription/transcript_store.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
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
    std::string s = mask_sensitive_text(text);
    auto is_url_stop = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"' || c == '\'' ||
               c == '<' || c == '>' || c == ')' || c == ']';
    };
    // URL：http(s):// 或 www. 起至空白/引号/右括号，替换为 [链接]
    {
        std::string out;
        size_t i = 0;
        while (i < s.size()) {
            size_t len = 0;
            if (s.compare(i, 7, "http://") == 0 || s.compare(i, 8, "https://") == 0) {
                len = (s[i + 4] == 's') ? 8 : 7;
            } else if (s.compare(i, 4, "www.") == 0) {
                len = 4;
            }
            if (len == 0) {
                out.push_back(s[i++]);
                continue;
            }
            size_t j = i + len;
            while (j < s.size() && !is_url_stop(s[j])) ++j;
            // 去掉尾部的中文标点
            while (j > i + len && (static_cast<unsigned char>(s[j - 1]) >= 0x80)) --j;
            out += "[链接]";
            i = j;
        }
        s.swap(out);
    }
    // 邮箱：local@domain（domain 至少含一个 '.'），替换为 [邮箱]
    {
        auto is_local = [](unsigned char c) {
            return std::isalnum(c) || c == '.' || c == '_' || c == '%' || c == '+' || c == '-';
        };
        auto is_domain = [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-'; };
        std::string out;
        size_t i = 0;
        while (i < s.size()) {
            if (is_local(static_cast<unsigned char>(s[i]))) {
                size_t j = i;
                while (j < s.size() && is_local(static_cast<unsigned char>(s[j]))) ++j;
                if (j < s.size() && s[j] == '@' && j > i) {
                    size_t k = j + 1;
                    while (k < s.size() && is_domain(static_cast<unsigned char>(s[k]))) ++k;
                    const std::string domain = s.substr(j + 1, k - (j + 1));
                    const bool has_dot = domain.find('.') != std::string::npos &&
                                         domain.front() != '.' && domain.back() != '.';
                    if (has_dot) {
                        out += "[邮箱]";
                        i = k;
                        continue;
                    }
                }
                out.append(s, i, j - i);
                i = j;
            } else {
                out.push_back(s[i++]);
            }
        }
        s.swap(out);
    }
    return s;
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

std::string srt_timestamp(double seconds) {
    if (seconds < 0.0 || seconds != seconds) seconds = 0.0;  // 负值/NaN 归零
    long long total_ms = static_cast<long long>(seconds * 1000.0 + 0.5);
    const long long ms = total_ms % 1000;
    total_ms /= 1000;
    const long long s = total_ms % 60;
    total_ms /= 60;
    const long long m = total_ms % 60;
    const long long h = total_ms / 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld,%03lld", h, m, s, ms);
    return buf;
}

std::string format_transcript_txt(const Transcript& t, const std::string& title, bool mask_sensitive) {
    std::string out = title;
    if (!out.empty() && out.back() != '\n') out += "\n";
    out += "\n";
    for (const auto& s : t.segments) {
        const std::string raw = mask_transcript_text(s.text, mask_sensitive);
        const double sec = s.t < 0.0 ? 0.0 : s.t;
        const int total = static_cast<int>(sec);
        char ts[16];
        std::snprintf(ts, sizeof(ts), "%02d:%02d", total / 60, total % 60);
        out += std::string("[") + ts + "] " + speaker_label(s.speaker) + "：" + raw + "\n";
    }
    return out;
}

std::string format_transcript_srt(const Transcript& t, bool mask_sensitive) {
    if (t.segments.empty()) return "";
    std::string out;
    for (size_t i = 0; i < t.segments.size(); ++i) {
        const TranscriptSegment& s = t.segments[i];
        double start = s.t < 0.0 ? 0.0 : s.t;
        double end = start + 2.5;
        if (i + 1 < t.segments.size()) {
            const double next = t.segments[i + 1].t;
            if (next > start) end = next;
        }
        if (end - start < 0.5) end = start + 0.5;
        const std::string raw = mask_transcript_text(s.text, mask_sensitive);
        char idx[24];
        std::snprintf(idx, sizeof(idx), "%zu", i + 1);
        out += std::string(idx) + "\n";
        out += srt_timestamp(start) + " --> " + srt_timestamp(end) + "\n";
        out += speaker_label(s.speaker) + "：" + raw + "\n\n";
    }
    return out;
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
