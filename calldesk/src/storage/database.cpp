// SPDX-License-Identifier: GPL-3.0-or-later
#include "storage/database.h"

#include <sqlite3.h>

#include <utility>

namespace calldesk {
namespace {

std::string sqlite_err(sqlite3* db) { return db ? sqlite3_errmsg(db) : "database not open"; }

}  // namespace

SqlValue SqlValue::null() { return SqlValue(); }
SqlValue SqlValue::integer(int64_t v) {
    SqlValue s;
    s.type_ = Type::Int;
    s.int_ = v;
    return s;
}
SqlValue SqlValue::real(double v) {
    SqlValue s;
    s.type_ = Type::Double;
    s.double_ = v;
    return s;
}
SqlValue SqlValue::text(std::string v) {
    SqlValue s;
    s.type_ = Type::Text;
    s.text_ = std::move(v);
    return s;
}
int64_t SqlValue::as_int(int64_t def) const {
    if (type_ == Type::Int) return int_;
    if (type_ == Type::Double) return static_cast<int64_t>(double_);
    if (type_ == Type::Text) {
        try {
            return std::stoll(text_);
        } catch (...) {
            return def;
        }
    }
    return def;
}
double SqlValue::as_double(double def) const {
    if (type_ == Type::Double) return double_;
    if (type_ == Type::Int) return static_cast<double>(int_);
    if (type_ == Type::Text) {
        try {
            return std::stod(text_);
        } catch (...) {
            return def;
        }
    }
    return def;
}
std::string SqlValue::as_text(const std::string& def) const {
    if (type_ == Type::Text) return text_;
    if (type_ == Type::Int) return std::to_string(int_);
    return def;
}
bool SqlValue::as_bool(bool def) const {
    if (type_ == Type::Null) return def;
    return as_int() != 0;
}

Database::Database() = default;
Database::~Database() { close(); }

bool Database::open(const std::string& path, std::string* error) {
    close();
    int rc = sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                                                      SQLITE_OPEN_FULLMUTEX,
                             nullptr);
    if (rc != SQLITE_OK) {
        if (error) *error = sqlite_err(db_);
        close();
        return false;
    }
    sqlite3_busy_timeout(db_, 3000);
    exec("PRAGMA foreign_keys = ON;");
    return true;
}

void Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Database::exec(const std::string& sql, const SqlParams& params, std::string* error) {
    if (!db_) {
        if (error) *error = "database not open";
        return false;
    }
    if (params.empty()) {
        // 允许一次执行多条语句（迁移脚本）
        char* errmsg = nullptr;
        int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &errmsg);
        if (rc != SQLITE_OK) {
            if (error) *error = errmsg ? errmsg : sqlite_err(db_);
            if (errmsg) sqlite3_free(errmsg);
            return false;
        }
        return true;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite_err(db_);
        return false;
    }
    for (size_t i = 0; i < params.size(); ++i) {
        const SqlValue& v = params[i];
        int idx = static_cast<int>(i) + 1;
        switch (v.type()) {
            case SqlValue::Type::Null: sqlite3_bind_null(stmt, idx); break;
            case SqlValue::Type::Int: sqlite3_bind_int64(stmt, idx, v.as_int()); break;
            case SqlValue::Type::Double: sqlite3_bind_double(stmt, idx, v.as_double()); break;
            case SqlValue::Type::Text:
                sqlite3_bind_text(stmt, idx, v.as_text().c_str(), -1, SQLITE_TRANSIENT);
                break;
        }
    }
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
        if (error) *error = sqlite_err(db_);
        sqlite3_finalize(stmt);
        return false;
    }
    sqlite3_finalize(stmt);
    return true;
}

bool Database::query(const std::string& sql, const SqlParams& params,
                     const std::function<void(const SqlRow&)>& on_row, std::string* error) {
    if (!db_) {
        if (error) *error = "database not open";
        return false;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite_err(db_);
        return false;
    }
    for (size_t i = 0; i < params.size(); ++i) {
        const SqlValue& v = params[i];
        int idx = static_cast<int>(i) + 1;
        switch (v.type()) {
            case SqlValue::Type::Null: sqlite3_bind_null(stmt, idx); break;
            case SqlValue::Type::Int: sqlite3_bind_int64(stmt, idx, v.as_int()); break;
            case SqlValue::Type::Double: sqlite3_bind_double(stmt, idx, v.as_double()); break;
            case SqlValue::Type::Text:
                sqlite3_bind_text(stmt, idx, v.as_text().c_str(), -1, SQLITE_TRANSIENT);
                break;
        }
    }
    const int cols = sqlite3_column_count(stmt);
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        SqlRow row;
        row.reserve(static_cast<size_t>(cols));
        for (int c = 0; c < cols; ++c) {
            switch (sqlite3_column_type(stmt, c)) {
                case SQLITE_INTEGER:
                    row.push_back(SqlValue::integer(sqlite3_column_int64(stmt, c)));
                    break;
                case SQLITE_FLOAT:
                    row.push_back(SqlValue::real(sqlite3_column_double(stmt, c)));
                    break;
                case SQLITE_TEXT: {
                    const unsigned char* t = sqlite3_column_text(stmt, c);
                    int len = sqlite3_column_bytes(stmt, c);
                    row.push_back(SqlValue::text(
                        t ? std::string(reinterpret_cast<const char*>(t), static_cast<size_t>(len))
                          : std::string()));
                    break;
                }
                case SQLITE_NULL: row.push_back(SqlValue::null()); break;
                default: row.push_back(SqlValue::null()); break;
            }
        }
        if (on_row) on_row(row);
    }
    if (rc != SQLITE_DONE) {
        if (error) *error = sqlite_err(db_);
        sqlite3_finalize(stmt);
        return false;
    }
    sqlite3_finalize(stmt);
    return true;
}

std::vector<SqlRow> Database::query_rows(const std::string& sql, const SqlParams& params,
                                         std::string* error) {
    std::vector<SqlRow> rows;
    query(sql, params, [&rows](const SqlRow& r) { rows.push_back(r); }, error);
    return rows;
}

int64_t Database::query_int(const std::string& sql, const SqlParams& params, int64_t def) {
    int64_t out = def;
    bool any = false;
    query(sql, params, [&out, &any, def](const SqlRow& r) {
        if (!any && !r.empty()) {
            out = r[0].as_int(def);
            any = true;
        }
    });
    return out;
}

int Database::last_insert_rowid() const { return db_ ? static_cast<int>(sqlite3_last_insert_rowid(db_)) : 0; }
int Database::changes() const { return db_ ? sqlite3_changes(db_) : 0; }

bool Database::begin(std::string* error) { return exec("BEGIN IMMEDIATE;", {}, error); }
bool Database::commit(std::string* error) { return exec("COMMIT;", {}, error); }
bool Database::rollback() { return exec("ROLLBACK;"); }

int Database::schema_version() { return static_cast<int>(query_int("PRAGMA user_version;")); }

bool Database::migrate(std::string* error) {
    if (!db_) {
        if (error) *error = "database not open";
        return false;
    }
    int version = schema_version();
    // 迁移只做向后兼容的追加变更（PRD 7.6.3）
    const char* kV1 =
        "CREATE TABLE IF NOT EXISTS accounts ("
        " id TEXT PRIMARY KEY, name TEXT NOT NULL, type TEXT NOT NULL DEFAULT 'pbx',"
        " enabled INTEGER NOT NULL DEFAULT 1, is_default_outbound INTEGER NOT NULL DEFAULT 0,"
        " display TEXT NOT NULL DEFAULT '', username TEXT NOT NULL DEFAULT '',"
        " secret_ref TEXT NOT NULL DEFAULT '', domain TEXT NOT NULL DEFAULT '',"
        " server TEXT NOT NULL DEFAULT '', transport TEXT NOT NULL DEFAULT 'udp',"
        " srtp TEXT NOT NULL DEFAULT 'optional', reg_expires INTEGER NOT NULL DEFAULT 300,"
        " keepalive INTEGER NOT NULL DEFAULT 30, stun TEXT NOT NULL DEFAULT '',"
        " srv_on INTEGER NOT NULL DEFAULT 0, srv_domain TEXT NOT NULL DEFAULT '',"
        " srv_mode TEXT NOT NULL DEFAULT 'srv_prefer',"
        " ob_on INTEGER NOT NULL DEFAULT 0, ob_proxy TEXT NOT NULL DEFAULT '',"
        " ob_auth TEXT NOT NULL DEFAULT 'same', ob_media TEXT NOT NULL DEFAULT 'sip_only',"
        " ob_username TEXT NOT NULL DEFAULT '', ob_secret_ref TEXT NOT NULL DEFAULT '',"
        " codecs TEXT NOT NULL DEFAULT '[\"PCMA\",\"opus\",\"G722\",\"PCMU\"]',"
        " prefix TEXT NOT NULL DEFAULT '', max_concurrency INTEGER NOT NULL DEFAULT 1,"
        " auto_answer INTEGER NOT NULL DEFAULT 0, ai_auto_receive INTEGER NOT NULL DEFAULT 0,"
        " created_at INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS call_records ("
        " id TEXT PRIMARY KEY, call_id TEXT NOT NULL DEFAULT '', direction TEXT NOT NULL,"
        " number TEXT NOT NULL, number_masked TEXT NOT NULL DEFAULT '',"
        " contact_id TEXT NOT NULL DEFAULT '', result TEXT NOT NULL DEFAULT 'answered',"
        " duration_sec INTEGER NOT NULL DEFAULT 0, ring_sec INTEGER NOT NULL DEFAULT 0,"
        " started_at INTEGER NOT NULL, ended_at INTEGER NOT NULL DEFAULT 0,"
        " account_id TEXT NOT NULL DEFAULT '', agent_ext TEXT NOT NULL DEFAULT '',"
        " ai_involved INTEGER NOT NULL DEFAULT 0, ai_duration_sec INTEGER NOT NULL DEFAULT 0,"
        " transfer_target TEXT NOT NULL DEFAULT '', recording_id TEXT NOT NULL DEFAULT '',"
        " transcript_status TEXT NOT NULL DEFAULT 'none',"
        " mail_status TEXT NOT NULL DEFAULT 'none', created_at INTEGER NOT NULL DEFAULT 0,"
        " attempt_key TEXT NOT NULL DEFAULT '', caller_kind TEXT NOT NULL DEFAULT 'unknown',"
        " called TEXT NOT NULL DEFAULT '', outcome TEXT NOT NULL DEFAULT '',"
        " end_reason TEXT NOT NULL DEFAULT '', sip_final_status INTEGER NOT NULL DEFAULT 0,"
        " failure_stage TEXT NOT NULL DEFAULT '', error_class TEXT NOT NULL DEFAULT '',"
        " in_business_hours INTEGER, config_version INTEGER,"
        " backend_connect_ms INTEGER, first_audio_ms INTEGER,"
        " user_turns INTEGER NOT NULL DEFAULT 0, ai_responses INTEGER NOT NULL DEFAULT 0,"
        " interruptions INTEGER NOT NULL DEFAULT 0, tool_calls TEXT NOT NULL DEFAULT '{}',"
        " transfer_requested INTEGER NOT NULL DEFAULT 0,"
        " transfer_trigger TEXT NOT NULL DEFAULT '', transfer_result TEXT NOT NULL DEFAULT '',"
        " transfer_attempts INTEGER NOT NULL DEFAULT 0, transfer_method TEXT NOT NULL DEFAULT '',"
        " codec TEXT NOT NULL DEFAULT '', rx_packets INTEGER NOT NULL DEFAULT 0,"
        " tx_packets INTEGER NOT NULL DEFAULT 0, rx_lost INTEGER NOT NULL DEFAULT 0,"
        " jitter_ms REAL NOT NULL DEFAULT 0, summary TEXT NOT NULL DEFAULT '');"
        "CREATE INDEX IF NOT EXISTS idx_call_records_started ON call_records(started_at DESC);"
        "CREATE INDEX IF NOT EXISTS idx_call_records_number ON call_records(number);"
        "CREATE INDEX IF NOT EXISTS idx_call_records_result ON call_records(result);"
        "CREATE INDEX IF NOT EXISTS idx_call_records_call_id ON call_records(call_id);"
        "CREATE TABLE IF NOT EXISTS recordings ("
        " id TEXT PRIMARY KEY, call_record_id TEXT NOT NULL DEFAULT '',"
        " file_name TEXT NOT NULL, file_path TEXT NOT NULL, format TEXT NOT NULL DEFAULT 'wav',"
        " sample_rate INTEGER NOT NULL DEFAULT 16000, channels INTEGER NOT NULL DEFAULT 2,"
        " size_bytes INTEGER NOT NULL DEFAULT 0, duration_sec INTEGER NOT NULL DEFAULT 0,"
        " retention_until INTEGER, deleted_at INTEGER, created_at INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX IF NOT EXISTS idx_recordings_record ON recordings(call_record_id);"
        "CREATE TABLE IF NOT EXISTS transcripts ("
        " recording_id TEXT PRIMARY KEY, call_record_id TEXT NOT NULL DEFAULT '',"
        " segments TEXT NOT NULL DEFAULT '[]', summary TEXT NOT NULL DEFAULT '{}',"
        " speaker_count INTEGER NOT NULL DEFAULT 0, source TEXT NOT NULL DEFAULT '',"
        " updated_at INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS contacts ("
        " id TEXT PRIMARY KEY, name TEXT NOT NULL, number TEXT NOT NULL DEFAULT '',"
        " type TEXT NOT NULL DEFAULT 'customer', company TEXT NOT NULL DEFAULT '',"
        " title TEXT NOT NULL DEFAULT '', ext TEXT NOT NULL DEFAULT '',"
        " group_name TEXT NOT NULL DEFAULT '', ai_handover INTEGER NOT NULL DEFAULT 0,"
        " ai_whitelist INTEGER NOT NULL DEFAULT 0, tags TEXT NOT NULL DEFAULT '[]',"
        " note TEXT NOT NULL DEFAULT '', extra TEXT NOT NULL DEFAULT '{}',"
        " created_at INTEGER NOT NULL DEFAULT 0, updated_at INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX IF NOT EXISTS idx_contacts_number ON contacts(number);"
        "CREATE TABLE IF NOT EXISTS settings ("
        " key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS mail_queue ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, call_record_id TEXT NOT NULL DEFAULT '',"
        " status TEXT NOT NULL DEFAULT 'pending', attempts INTEGER NOT NULL DEFAULT 0,"
        " last_error TEXT NOT NULL DEFAULT '', payload TEXT NOT NULL DEFAULT '{}',"
        " created_at INTEGER NOT NULL DEFAULT 0, sent_at INTEGER, next_attempt_at INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE IF NOT EXISTS updates ("
        " task_id TEXT PRIMARY KEY, last_poll_at INTEGER NOT NULL DEFAULT 0,"
        " state TEXT NOT NULL DEFAULT '', target_version TEXT NOT NULL DEFAULT '',"
        " downloaded_version TEXT NOT NULL DEFAULT '', pending_install INTEGER NOT NULL DEFAULT 0,"
        " reason_code TEXT NOT NULL DEFAULT '', expires_at TEXT NOT NULL DEFAULT '',"
        " last_error TEXT NOT NULL DEFAULT '');"
        "CREATE TABLE IF NOT EXISTS telemetry_state ("
        " id INTEGER PRIMARY KEY CHECK (id = 1), last_beat_at INTEGER,"
        " last_latency_ms INTEGER, applied_manifest_version INTEGER,"
        " rejected_manifest_version INTEGER, manifest_error TEXT NOT NULL DEFAULT '',"
        " last_report_interval_sec INTEGER, heartbeat_interval_sec INTEGER,"
        " outbox_pending INTEGER NOT NULL DEFAULT 0, outbox_oldest_age_s REAL NOT NULL DEFAULT 0,"
        " dropped_total INTEGER NOT NULL DEFAULT 0, last_error TEXT NOT NULL DEFAULT '');"
        "CREATE TABLE IF NOT EXISTS diag_state ("
        " id INTEGER PRIMARY KEY CHECK (id = 1), sip_on INTEGER NOT NULL DEFAULT 0,"
        " debug_on INTEGER NOT NULL DEFAULT 0, level TEXT NOT NULL DEFAULT 'debug',"
        " nic TEXT NOT NULL DEFAULT 'auto', size_mb INTEGER NOT NULL DEFAULT 50,"
        " dir TEXT NOT NULL DEFAULT '', keep_days INTEGER NOT NULL DEFAULT 7,"
        " modules TEXT NOT NULL DEFAULT '[\"sip\",\"udp\",\"rtp\",\"ai\",\"asr\"]',"
        " redact INTEGER NOT NULL DEFAULT 1, incident_keep INTEGER NOT NULL DEFAULT 1);"
        "CREATE TABLE IF NOT EXISTS relay_outbox ("
        " event_id TEXT PRIMARY KEY, type TEXT NOT NULL, schema_version INTEGER NOT NULL DEFAULT 1,"
        " occurred_at TEXT NOT NULL, payload TEXT NOT NULL, status TEXT NOT NULL DEFAULT 'pending',"
        " attempts INTEGER NOT NULL DEFAULT 0, reason TEXT NOT NULL DEFAULT '',"
        " created_at INTEGER NOT NULL DEFAULT 0, sent_at INTEGER,"
        " payload_hash TEXT NOT NULL DEFAULT '');"
        "CREATE INDEX IF NOT EXISTS idx_outbox_status ON relay_outbox(status, created_at);"
        "CREATE TABLE IF NOT EXISTS relay_state ("
        " key TEXT PRIMARY KEY, value TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS update_journal ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT, task_id TEXT NOT NULL,"
        " state TEXT NOT NULL, detail TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL DEFAULT 0);";

    if (version < 1) {
        if (!exec("BEGIN;", {}, error)) return false;
        if (!exec(kV1, {}, error)) {
            rollback();
            return false;
        }
        if (!exec("PRAGMA user_version = 1;", {}, error)) {
            rollback();
            return false;
        }
        if (!commit(error)) return false;
        version = 1;
    }
    return true;
}

}  // namespace calldesk
