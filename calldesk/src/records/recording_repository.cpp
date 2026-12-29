// SPDX-License-Identifier: GPL-3.0-or-later
#include "records/recording_repository.h"

#include <filesystem>
#include <system_error>

#include "core/time_util.h"

namespace fs = std::filesystem;

namespace calldesk {

namespace {

const char* kFromClause =
    " FROM recordings r "
    "LEFT JOIN call_records c ON c.id = r.call_record_id "
    "LEFT JOIN contacts cn ON cn.id = c.contact_id ";

const char* kSelectColumns =
    "SELECT r.id, r.call_record_id, COALESCE(c.call_id,''), r.file_name, r.file_path, r.format, "
    "r.sample_rate, r.channels, r.size_bytes, r.duration_sec, r.retention_until, r.deleted_at, "
    "r.created_at, COALESCE(cn.name,''), COALESCE(c.number,''), COALESCE(c.direction,''), "
    "COALESCE(c.result,''), COALESCE(c.account_id,''), COALESCE(c.ai_involved,0), "
    "COALESCE(c.transcript_status,'none'), COALESCE(c.started_at,0)";

std::string escape_like(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '%' || c == '_' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

void append_where(const RecordingQuery& q, std::string& sql, SqlParams& params) {
    std::string w;
    auto add = [&w](const std::string& cond) {
        w += w.empty() ? " WHERE " : " AND ";
        w += cond;
    };
    add(q.trash_only ? "r.deleted_at IS NOT NULL AND r.deleted_at != 0"
                     : "(r.deleted_at IS NULL OR r.deleted_at = 0)");
    if (!q.search.empty()) {
        const std::string like = "%" + escape_like(q.search) + "%";
        add("(COALESCE(cn.name,'') LIKE ? ESCAPE '\\' OR COALESCE(c.number,'') LIKE ? ESCAPE '\\' "
            "OR r.id LIKE ? ESCAPE '\\' OR EXISTS(SELECT 1 FROM transcripts t "
            "WHERE t.recording_id = r.id AND t.segments LIKE ? ESCAPE '\\'))");
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
    }
    if (!q.direction.empty()) {
        add("COALESCE(c.direction,'') = ?");
        params.push_back(SqlValue::text(q.direction));
    }
    if (!q.transcript.empty()) {
        if (q.transcript == "done") {
            add("COALESCE(c.transcript_status,'none') = 'done'");
        } else if (q.transcript == "pending") {
            add("COALESCE(c.transcript_status,'none') != 'done'");
        }
    }
    if (!q.account_id.empty()) {
        add("COALESCE(c.account_id,'') = ?");
        params.push_back(SqlValue::text(q.account_id));
    }
    if (q.ai_filter == 0 || q.ai_filter == 1) {
        add("COALESCE(c.ai_involved,0) = ?");
        params.push_back(SqlValue::integer(q.ai_filter));
    }
    if (q.from_ms > 0) {
        add("COALESCE(c.started_at, r.created_at) >= ?");
        params.push_back(SqlValue::integer(q.from_ms));
    }
    if (q.to_ms > 0) {
        add("COALESCE(c.started_at, r.created_at) <= ?");
        params.push_back(SqlValue::integer(q.to_ms));
    }
    sql += w;
}

}  // namespace

RecordingRow RecordingRepository::row_to_recording(const SqlRow& r, int b) {
    RecordingRow o;
    o.id = r[b + 0].as_text();
    o.call_record_id = r[b + 1].as_text();
    o.call_id = r[b + 2].as_text();
    o.file_name = r[b + 3].as_text();
    o.file_path = r[b + 4].as_text();
    o.format = r[b + 5].as_text();
    o.sample_rate = static_cast<int>(r[b + 6].as_int());
    o.channels = static_cast<int>(r[b + 7].as_int());
    o.size_bytes = r[b + 8].as_int();
    o.duration_sec = static_cast<int>(r[b + 9].as_int());
    o.retention_until = r[b + 10].as_int();
    o.deleted_at = r[b + 11].as_int();
    o.created_at = r[b + 12].as_int();
    o.contact_name = r[b + 13].as_text();
    o.number = r[b + 14].as_text();
    o.direction = r[b + 15].as_text();
    o.result = r[b + 16].as_text();
    o.account_id = r[b + 17].as_text();
    o.ai_involved = r[b + 18].as_int() != 0;
    o.transcript_status = r[b + 19].as_text();
    o.started_at = r[b + 20].as_int();
    return o;
}

RecordingRepository::RecordingRepository(Database& db) : db_(db) {}

bool RecordingRepository::insert(const media::FinishedRecording& rec, int64_t retention_until,
                                 int64_t now_ms, std::string* error) {
    if (rec.recording_id.empty()) {
        if (error) *error = "缺少录音编号";
        return false;
    }
    if (!db_.exec(
            "INSERT OR REPLACE INTO recordings(id, call_record_id, file_name, file_path, format, "
            "sample_rate, channels, size_bytes, duration_sec, retention_until, deleted_at, created_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,NULL,?);",
            {SqlValue::text(rec.recording_id), SqlValue::text(rec.call_record_id),
             SqlValue::text(rec.file_name), SqlValue::text(rec.file_path),
             SqlValue::text(rec.format.empty() ? "wav" : rec.format),
             SqlValue::integer(rec.sample_rate), SqlValue::integer(rec.channels),
             SqlValue::integer(static_cast<int64_t>(rec.size_bytes)),
             SqlValue::integer(rec.duration_sec), SqlValue::integer(retention_until),
             SqlValue::integer(now_ms)},
            error)) {
        return false;
    }
    if (!rec.call_record_id.empty()) {
        return db_.exec(
            "UPDATE call_records SET recording_id = ? WHERE id = ?;",
            {SqlValue::text(rec.recording_id), SqlValue::text(rec.call_record_id)}, error);
    }
    return true;
}

bool RecordingRepository::insert_recovered(const media::RecoveredRecording& rec, int64_t now_ms,
                                           std::string* error) {
    const bool is_mp3 = rec.file_name.size() >= 4 &&
                        rec.file_name.compare(rec.file_name.size() - 4, 4, ".mp3") == 0;
    return db_.exec(
        "INSERT OR IGNORE INTO recordings(id, call_record_id, file_name, file_path, format, "
        "sample_rate, channels, size_bytes, duration_sec, retention_until, deleted_at, created_at) "
        "VALUES(?,?,?,?,?,?,?,?,?,NULL,NULL,?);",
        {SqlValue::text(rec.recording_id), SqlValue::text(""), SqlValue::text(rec.file_name),
         SqlValue::text(rec.file_path), SqlValue::text(is_mp3 ? "mp3" : "wav"),
         SqlValue::integer(16000),
         SqlValue::integer(2), SqlValue::integer(static_cast<int64_t>(rec.size_bytes)),
         SqlValue::integer(rec.duration_sec), SqlValue::integer(now_ms)},
        error);
}

bool RecordingRepository::get(const std::string& id, RecordingRow& out) {
    const auto rows = db_.query_rows(std::string(kSelectColumns) + kFromClause + "WHERE r.id = ?;",
                                     {SqlValue::text(id)});
    if (rows.empty()) return false;
    out = row_to_recording(rows[0], 0);
    return true;
}

std::vector<RecordingRow> RecordingRepository::list(const RecordingQuery& q) {
    std::string sql = std::string(kSelectColumns) + kFromClause;
    SqlParams params;
    append_where(q, sql, params);
    sql += "ORDER BY COALESCE(c.started_at, r.created_at) DESC, r.id DESC LIMIT ? OFFSET ?;";
    params.push_back(SqlValue::integer(q.limit));
    params.push_back(SqlValue::integer(q.offset));
    const auto rows = db_.query_rows(sql, params);
    std::vector<RecordingRow> out;
    out.reserve(rows.size());
    for (const SqlRow& r : rows) out.push_back(row_to_recording(r, 0));
    // 搜索命中时附带转写全文（供高亮统计）
    if (!q.search.empty()) {
        for (auto& rec : out) {
            const auto tr = db_.query_rows(
                "SELECT segments FROM transcripts WHERE recording_id = ?;",
                {SqlValue::text(rec.id)});
            if (!tr.empty()) rec.transcript_text = tr[0][0].as_text();
        }
    }
    return out;
}

int RecordingRepository::count(const RecordingQuery& q) {
    std::string sql = std::string("SELECT COUNT(*) ") + kFromClause;
    SqlParams params;
    append_where(q, sql, params);
    sql += ";";
    return static_cast<int>(db_.query_int(sql, params));
}

RecordingStats RecordingRepository::stats(int64_t now_ms, int retention_days,
                                          uint64_t storage_bytes) {
    RecordingStats s;
    s.retention_days = retention_days;
    s.storage_bytes = storage_bytes;

    const CivilTime local = civil_from_ms_local(now_ms);
    const CivilTime month_start{local.year, local.month, 1, 0, 0, 0};
    const CivilTime next_month = local.month == 12
                                     ? CivilTime{local.year + 1, 1, 1, 0, 0, 0}
                                     : CivilTime{local.year, local.month + 1, 1, 0, 0, 0};
    // 本地时区偏移 = 当日 00:00 本地 epoch - 同一日期 00:00 UTC（月内按同一偏移近似）
    const int64_t offset = start_of_day_local(now_ms) -
                           ms_from_civil_utc(CivilTime{local.year, local.month, local.day, 0, 0, 0});
    auto local_to_ms = [offset](const CivilTime& c) -> int64_t {
        return ms_from_civil_utc(c) - offset;
    };
    const int64_t from = local_to_ms(month_start);
    const int64_t to = local_to_ms(next_month) - 1;
    s.month_count = static_cast<int>(db_.query_int(
        "SELECT COUNT(DISTINCT r.id) FROM recordings r LEFT JOIN call_records c ON c.id = r.call_record_id "
        "WHERE (r.deleted_at IS NULL OR r.deleted_at = 0) "
        "AND COALESCE(c.started_at, r.created_at) BETWEEN ? AND ?;",
        {SqlValue::integer(from), SqlValue::integer(to)}));
    s.transcript_due = static_cast<int>(db_.query_int(
        "SELECT COUNT(*) FROM recordings r LEFT JOIN call_records c ON c.id = r.call_record_id "
        "WHERE (r.deleted_at IS NULL OR r.deleted_at = 0) AND COALESCE(c.caller_kind,'unknown') != 'extension';"));
    s.transcript_done = static_cast<int>(db_.query_int(
        "SELECT COUNT(*) FROM recordings r LEFT JOIN call_records c ON c.id = r.call_record_id "
        "WHERE (r.deleted_at IS NULL OR r.deleted_at = 0) AND COALESCE(c.caller_kind,'unknown') != 'extension' "
        "AND COALESCE(c.transcript_status,'none') = 'done';"));
    s.transcript_done_percent =
        s.transcript_due > 0 ? (s.transcript_done * 100 + s.transcript_due / 2) / s.transcript_due : 0;
    return s;
}

std::string RecordingRepository::default_trash_dir(const std::string& recordings_dir) {
    return (fs::path(recordings_dir) / ".trash").string();
}

RetentionReport RecordingRepository::run_retention(int64_t now_ms, const std::string& trash_dir,
                                                   int trash_keep_days) {
    RetentionReport rep;
    if (trash_dir.empty()) return rep;
    std::error_code ec;
    fs::create_directories(trash_dir, ec);

    // 1) 到期 → 移入回收站
    const auto expired = db_.query_rows(
        "SELECT id, file_name, file_path FROM recordings "
        "WHERE (deleted_at IS NULL OR deleted_at = 0) AND retention_until IS NOT NULL "
        "AND retention_until > 0 AND retention_until <= ?;",
        {SqlValue::integer(now_ms)});
    for (const SqlRow& r : expired) {
        const std::string id = r[0].as_text();
        const std::string name = r[1].as_text();
        const std::string path = r[2].as_text();
        const fs::path target = fs::path(trash_dir) / name;
        std::error_code e2;
        bool moved = true;
        if (fs::exists(path, e2)) {
            fs::rename(path, target, e2);
            if (e2) {
                fs::copy_file(path, target, fs::copy_options::overwrite_existing, e2);
                if (!e2) fs::remove(path, e2);
            }
            moved = !e2;
        }
        if (!moved) {
            ++rep.failed;
            continue;
        }
        db_.exec("UPDATE recordings SET deleted_at = ? WHERE id = ?;",
                 {SqlValue::integer(now_ms), SqlValue::text(id)});
        rep.moved_to_trash.push_back(id);
    }

    // 2) 回收站超过 7 天 → 物理删除
    const int64_t cutoff = now_ms - static_cast<int64_t>(trash_keep_days) * 86400000LL;
    const auto purged = db_.query_rows(
        "SELECT id, file_name, file_path FROM recordings "
        "WHERE deleted_at IS NOT NULL AND deleted_at != 0 AND deleted_at <= ?;",
        {SqlValue::integer(cutoff)});
    for (const SqlRow& r : purged) {
        const std::string id = r[0].as_text();
        const std::string name = r[1].as_text();
        const std::string path = r[2].as_text();
        std::error_code e2;
        if (!name.empty()) fs::remove(fs::path(trash_dir) / name, e2);
        if (!path.empty()) fs::remove(path, e2);
        db_.exec("DELETE FROM transcripts WHERE recording_id = ?;", {SqlValue::text(id)});
        db_.exec("DELETE FROM recordings WHERE id = ?;", {SqlValue::text(id)});
        db_.exec("UPDATE call_records SET recording_id = '' WHERE recording_id = ?;",
                 {SqlValue::text(id)});
        rep.purged.push_back(id);
    }
    return rep;
}

bool RecordingRepository::restore_from_trash(const std::string& id, const std::string& trash_dir) {
    RecordingRow row;
    if (!get(id, row)) return false;
    if (row.deleted_at == 0) return true;
    const fs::path src = fs::path(trash_dir) / row.file_name;
    const fs::path dst = row.file_path;
    std::error_code ec;
    if (fs::exists(src, ec)) {
        fs::create_directories(dst.parent_path(), ec);
        fs::rename(src, dst, ec);
        if (ec) {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            if (!ec) fs::remove(src, ec);
        }
        if (ec) return false;
    }
    return db_.exec("UPDATE recordings SET deleted_at = NULL WHERE id = ?;", {SqlValue::text(id)});
}

bool RecordingRepository::purge_now(const std::string& id, const std::string& trash_dir) {
    RecordingRow row;
    if (!get(id, row)) return false;
    std::error_code ec;
    if (!row.file_path.empty()) fs::remove(row.file_path, ec);
    if (!trash_dir.empty()) fs::remove(fs::path(trash_dir) / row.file_name, ec);
    db_.exec("DELETE FROM transcripts WHERE recording_id = ?;", {SqlValue::text(id)});
    db_.exec("DELETE FROM recordings WHERE id = ?;", {SqlValue::text(id)});
    db_.exec("UPDATE call_records SET recording_id = '' WHERE recording_id = ?;",
             {SqlValue::text(id)});
    return true;
}

}  // namespace calldesk
