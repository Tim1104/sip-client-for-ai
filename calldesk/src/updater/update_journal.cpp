// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater/update_journal.h"

namespace calldesk::updater {

namespace {

JournalTask row_to_task(const SqlRow& r) {
    JournalTask t;
    t.id = r[0].as_text();
    t.task_json = r[1].as_text();
    t.state = r[2].as_text();
    t.accepted = r[3].as_int() != 0;
    t.previous = r[4].as_text();
    t.candidate = r[5].as_text();
    t.reason = r[6].as_text();
    t.report = r[7].as_text();
    t.report_reason = r[8].as_text();
    t.pending = r[9].as_int() != 0;
    t.updated_at = r[10].as_int();
    return t;
}

const char* kSelectCols =
    "id, task_json, state, accepted, previous, candidate, reason, report, report_reason, "
    "pending, updated_at";

}  // namespace

UpdateJournal::~UpdateJournal() { close(); }

bool UpdateJournal::open(const std::string& path, std::string* error) {
    if (!db_.open(path, error)) return false;
    const bool ok =
        db_.exec("CREATE TABLE IF NOT EXISTS updater_meta ("
                 "key TEXT PRIMARY KEY, value TEXT NOT NULL);") &&
        db_.exec("CREATE TABLE IF NOT EXISTS update_tasks ("
                 "id TEXT PRIMARY KEY, task_json TEXT NOT NULL, state TEXT NOT NULL, "
                 "accepted INTEGER NOT NULL DEFAULT 0, previous TEXT NOT NULL DEFAULT '', "
                 "candidate TEXT NOT NULL DEFAULT '', reason TEXT NOT NULL DEFAULT '', "
                 "report TEXT NOT NULL DEFAULT '', report_reason TEXT NOT NULL DEFAULT '', "
                 "pending INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL DEFAULT 0);");
    if (!ok && error) *error = "journal-open-failed";
    return ok;
}

void UpdateJournal::close() {
    if (db_.is_open()) db_.close();
}

bool UpdateJournal::exists_row(const std::string& task_id) {
    return db_.query_int("SELECT COUNT(*) FROM update_tasks WHERE id = ?;",
                         {SqlValue::text(task_id)}) > 0;
}

bool UpdateJournal::get(const std::string& task_id, JournalTask* out) {
    const auto rows = db_.query_rows(
        std::string("SELECT ") + kSelectCols + " FROM update_tasks WHERE id = ?;",
        {SqlValue::text(task_id)});
    if (rows.empty()) return false;
    if (out) *out = row_to_task(rows[0]);
    return true;
}

bool UpdateJournal::active(JournalTask* out) {
    // recovery_failed 也视为活动（阻断新任务，只能人工修复）
    const auto rows = db_.query_rows(
        std::string("SELECT ") + kSelectCols +
            " FROM update_tasks WHERE state NOT IN ('succeeded','failed','rolled_back') "
            "ORDER BY rowid LIMIT 1;");
    if (rows.empty()) return false;
    if (out) *out = row_to_task(rows[0]);
    return true;
}

std::vector<JournalTask> UpdateJournal::pending_reports() {
    std::vector<JournalTask> out;
    const auto rows = db_.query_rows(
        std::string("SELECT ") + kSelectCols +
        " FROM update_tasks WHERE pending = 1 ORDER BY rowid;");
    for (const auto& r : rows) out.push_back(row_to_task(r));
    return out;
}

void UpdateJournal::set_stable_if_absent(const std::string& release_json) {
    db_.exec("INSERT OR IGNORE INTO updater_meta(key, value) VALUES('stable_release', ?);",
             {SqlValue::text(release_json)});
}

void UpdateJournal::set_stable(const std::string& release_json) {
    db_.exec("INSERT OR REPLACE INTO updater_meta(key, value) VALUES('stable_release', ?);",
             {SqlValue::text(release_json)});
}

std::string UpdateJournal::stable_release() {
    const auto rows = db_.query_rows(
        "SELECT value FROM updater_meta WHERE key = 'stable_release';");
    return rows.empty() ? std::string() : rows[0][0].as_text();
}

void UpdateJournal::claim(const std::string& task_id, const std::string& task_json,
                          int64_t now_ms) {
    if (exists_row(task_id)) return;
    db_.exec(
        "INSERT INTO update_tasks(id, task_json, state, updated_at) VALUES(?,?, 'claiming', ?);",
        {SqlValue::text(task_id), SqlValue::text(task_json), SqlValue::integer(now_ms)});
}

void UpdateJournal::mark_accepted(const std::string& task_id, int64_t now_ms) {
    db_.exec(
        "UPDATE update_tasks SET accepted = 1, "
        "state = CASE WHEN state = 'claiming' THEN 'prepared' ELSE state END, "
        "updated_at = ? WHERE id = ?;",
        {SqlValue::integer(now_ms), SqlValue::text(task_id)});
}

void UpdateJournal::transition(const std::string& task_id, const std::string& state,
                               const std::string& reason, const std::string& report,
                               const std::string& report_reason, int64_t now_ms,
                               const std::string& previous, const std::string& candidate) {
    db_.exec(
        "UPDATE update_tasks SET state = ?, reason = ?, "
        "previous = CASE WHEN ? <> '' THEN ? ELSE previous END, "
        "candidate = CASE WHEN ? <> '' THEN ? ELSE candidate END, "
        "updated_at = ? WHERE id = ?;",
        {SqlValue::text(state), SqlValue::text(reason), SqlValue::text(previous),
         SqlValue::text(previous), SqlValue::text(candidate), SqlValue::text(candidate),
         SqlValue::integer(now_ms), SqlValue::text(task_id)});
    if (!report.empty()) {
        db_.exec(
            "UPDATE update_tasks SET report = ?, report_reason = ?, pending = 1 WHERE id = ?;",
            {SqlValue::text(report), SqlValue::text(report_reason), SqlValue::text(task_id)});
    }
}

void UpdateJournal::commit(const std::string& task_id, const std::string& release_json,
                           int64_t now_ms) {
    db_.begin();
    db_.exec("INSERT OR REPLACE INTO updater_meta(key, value) VALUES('stable_release', ?);",
             {SqlValue::text(release_json)});
    db_.exec(
        "UPDATE update_tasks SET state = 'succeeded', reason = '', report = 'succeeded', "
        "report_reason = '', pending = 1, candidate = ?, updated_at = ? WHERE id = ?;",
        {SqlValue::text(release_json), SqlValue::integer(now_ms), SqlValue::text(task_id)});
    db_.commit();
}

void UpdateJournal::acknowledge(const std::string& task_id, const std::string& state,
                                const std::string& reason_code) {
    db_.exec(
        "UPDATE update_tasks SET pending = 0 WHERE id = ? AND report = ? AND report_reason = ?;",
        {SqlValue::text(task_id), SqlValue::text(state), SqlValue::text(reason_code)});
}

}  // namespace calldesk::updater
