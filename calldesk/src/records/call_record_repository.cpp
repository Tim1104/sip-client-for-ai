// SPDX-License-Identifier: GPL-3.0-or-later
#include "records/call_record_repository.h"

#include <sstream>

#include "core/format.h"
#include "core/time_util.h"

namespace calldesk {
namespace {

const char* kSelectColumns =
    "r.id,r.call_id,r.direction,r.number,r.number_masked,r.contact_id,r.result,r.duration_sec,"
    "r.ring_sec,r.started_at,r.ended_at,r.account_id,r.agent_ext,r.ai_involved,"
    "r.ai_duration_sec,r.transfer_target,r.recording_id,r.transcript_status,r.mail_status,"
    "r.created_at,r.attempt_key,r.caller_kind,r.called,r.outcome,r.end_reason,"
    "r.sip_final_status,r.failure_stage,r.error_class,r.in_business_hours,r.config_version,"
    "r.backend_connect_ms,r.first_audio_ms,r.user_turns,r.ai_responses,r.interruptions,"
    "r.tool_calls,r.transfer_requested,r.transfer_trigger,r.transfer_result,"
    "r.transfer_attempts,r.transfer_method,r.codec,r.rx_packets,r.tx_packets,r.rx_lost,"
    "r.jitter_ms,r.summary,COALESCE(c.name,'')";

constexpr int kColumnCount = 48;

}  // namespace

CallRecordRepository::CallRecordRepository(Database& db) : db_(db) {}

CallRecord CallRecordRepository::row_to_record(const SqlRow& row) {
    CallRecord r;
    r.id = row[0].as_text();
    r.call_id = row[1].as_text();
    r.direction = row[2].as_text();
    r.number = row[3].as_text();
    r.number_masked = row[4].as_text();
    r.contact_id = row[5].as_text();
    r.result = row[6].as_text();
    r.duration_sec = static_cast<int>(row[7].as_int());
    r.ring_sec = static_cast<int>(row[8].as_int());
    r.started_at = row[9].as_int();
    r.ended_at = row[10].as_int();
    r.account_id = row[11].as_text();
    r.agent_ext = row[12].as_text();
    r.ai_involved = row[13].as_bool();
    r.ai_duration_sec = static_cast<int>(row[14].as_int());
    r.transfer_target = row[15].as_text();
    r.recording_id = row[16].as_text();
    r.transcript_status = row[17].as_text();
    r.mail_status = row[18].as_text();
    r.created_at = row[19].as_int();
    r.attempt_key = row[20].as_text();
    r.caller_kind = row[21].as_text();
    r.called = row[22].as_text();
    r.outcome = row[23].as_text();
    r.end_reason = row[24].as_text();
    r.sip_final_status = static_cast<int>(row[25].as_int());
    r.failure_stage = row[26].as_text();
    r.error_class = row[27].as_text();
    r.in_business_hours = row[28].is_null() ? -1 : static_cast<int>(row[28].as_int());
    r.config_version = row[29].is_null() ? -1 : static_cast<int>(row[29].as_int());
    r.backend_connect_ms = row[30].is_null() ? -1 : static_cast<int>(row[30].as_int());
    r.first_audio_ms = row[31].is_null() ? -1 : static_cast<int>(row[31].as_int());
    r.user_turns = static_cast<int>(row[32].as_int());
    r.ai_responses = static_cast<int>(row[33].as_int());
    r.interruptions = static_cast<int>(row[34].as_int());
    r.tool_calls_json = row[35].as_text();
    r.transfer_requested = row[36].as_bool();
    r.transfer_trigger = row[37].as_text();
    r.transfer_result = row[38].as_text();
    r.transfer_attempts = static_cast<int>(row[39].as_int());
    r.transfer_method = row[40].as_text();
    r.codec = row[41].as_text();
    r.rx_packets = static_cast<int>(row[42].as_int());
    r.tx_packets = static_cast<int>(row[43].as_int());
    r.rx_lost = static_cast<int>(row[44].as_int());
    r.jitter_ms = row[45].as_double();
    r.summary_json = row[46].as_text();
    if (row.size() > 47) r.contact_name = row[47].as_text();
    return r;
}

namespace {

SqlParams record_params(const CallRecord& r) {
    return {
        SqlValue::text(r.id),
        SqlValue::text(r.call_id),
        SqlValue::text(r.direction),
        SqlValue::text(r.number),
        SqlValue::text(r.number_masked),
        SqlValue::text(r.contact_id),
        SqlValue::text(r.result),
        SqlValue::integer(r.duration_sec),
        SqlValue::integer(r.ring_sec),
        SqlValue::integer(r.started_at),
        SqlValue::integer(r.ended_at),
        SqlValue::text(r.account_id),
        SqlValue::text(r.agent_ext),
        SqlValue::boolean(r.ai_involved),
        SqlValue::integer(r.ai_duration_sec),
        SqlValue::text(r.transfer_target),
        SqlValue::text(r.recording_id),
        SqlValue::text(r.transcript_status),
        SqlValue::text(r.mail_status),
        SqlValue::integer(r.created_at),
        SqlValue::text(r.attempt_key),
        SqlValue::text(r.caller_kind),
        SqlValue::text(r.called),
        SqlValue::text(r.outcome),
        SqlValue::text(r.end_reason),
        SqlValue::integer(r.sip_final_status),
        SqlValue::text(r.failure_stage),
        SqlValue::text(r.error_class),
        r.in_business_hours < 0 ? SqlValue::null() : SqlValue::integer(r.in_business_hours),
        r.config_version < 0 ? SqlValue::null() : SqlValue::integer(r.config_version),
        r.backend_connect_ms < 0 ? SqlValue::null() : SqlValue::integer(r.backend_connect_ms),
        r.first_audio_ms < 0 ? SqlValue::null() : SqlValue::integer(r.first_audio_ms),
        SqlValue::integer(r.user_turns),
        SqlValue::integer(r.ai_responses),
        SqlValue::integer(r.interruptions),
        SqlValue::text(r.tool_calls_json),
        SqlValue::boolean(r.transfer_requested),
        SqlValue::text(r.transfer_trigger),
        SqlValue::text(r.transfer_result),
        SqlValue::integer(r.transfer_attempts),
        SqlValue::text(r.transfer_method),
        SqlValue::text(r.codec),
        SqlValue::integer(r.rx_packets),
        SqlValue::integer(r.tx_packets),
        SqlValue::integer(r.rx_lost),
        SqlValue::real(r.jitter_ms),
        SqlValue::text(r.summary_json),
    };
}

}  // namespace

bool CallRecordRepository::insert(const CallRecord& r, std::string* error) {
    SqlParams params = record_params(r);
    return db_.exec(
        "INSERT OR REPLACE INTO call_records("
        "id,call_id,direction,number,number_masked,contact_id,result,duration_sec,ring_sec,"
        "started_at,ended_at,account_id,agent_ext,ai_involved,ai_duration_sec,transfer_target,"
        "recording_id,transcript_status,mail_status,created_at,attempt_key,caller_kind,called,"
        "outcome,end_reason,sip_final_status,failure_stage,error_class,in_business_hours,"
        "config_version,backend_connect_ms,first_audio_ms,user_turns,ai_responses,interruptions,"
        "tool_calls,transfer_requested,transfer_trigger,transfer_result,transfer_attempts,"
        "transfer_method,codec,rx_packets,tx_packets,rx_lost,jitter_ms,summary) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,"
        "?,?,?,?,?,?,?,?,?);",
        params, error);
}

bool CallRecordRepository::update(const CallRecord& r, std::string* error) {
    return db_.exec(
        "UPDATE call_records SET call_id=?,direction=?,number=?,number_masked=?,contact_id=?,"
        "result=?,duration_sec=?,ring_sec=?,started_at=?,ended_at=?,account_id=?,agent_ext=?,"
        "ai_involved=?,ai_duration_sec=?,transfer_target=?,recording_id=?,transcript_status=?,"
        "mail_status=?,created_at=?,attempt_key=?,caller_kind=?,called=?,outcome=?,end_reason=?,"
        "sip_final_status=?,failure_stage=?,error_class=?,in_business_hours=?,config_version=?,"
        "backend_connect_ms=?,first_audio_ms=?,user_turns=?,ai_responses=?,interruptions=?,"
        "tool_calls=?,transfer_requested=?,transfer_trigger=?,transfer_result=?,"
        "transfer_attempts=?,transfer_method=?,codec=?,rx_packets=?,tx_packets=?,rx_lost=?,"
        "jitter_ms=?,summary=? WHERE id=?",
        {SqlValue::text(r.call_id),      SqlValue::text(r.direction),
         SqlValue::text(r.number),       SqlValue::text(r.number_masked),
         SqlValue::text(r.contact_id),   SqlValue::text(r.result),
         SqlValue::integer(r.duration_sec), SqlValue::integer(r.ring_sec),
         SqlValue::integer(r.started_at), SqlValue::integer(r.ended_at),
         SqlValue::text(r.account_id),   SqlValue::text(r.agent_ext),
         SqlValue::boolean(r.ai_involved), SqlValue::integer(r.ai_duration_sec),
         SqlValue::text(r.transfer_target), SqlValue::text(r.recording_id),
         SqlValue::text(r.transcript_status), SqlValue::text(r.mail_status),
         SqlValue::integer(r.created_at), SqlValue::text(r.attempt_key),
         SqlValue::text(r.caller_kind),  SqlValue::text(r.called),
         SqlValue::text(r.outcome),      SqlValue::text(r.end_reason),
         SqlValue::integer(r.sip_final_status), SqlValue::text(r.failure_stage),
         SqlValue::text(r.error_class),
         r.in_business_hours < 0 ? SqlValue::null() : SqlValue::integer(r.in_business_hours),
         r.config_version < 0 ? SqlValue::null() : SqlValue::integer(r.config_version),
         r.backend_connect_ms < 0 ? SqlValue::null() : SqlValue::integer(r.backend_connect_ms),
         r.first_audio_ms < 0 ? SqlValue::null() : SqlValue::integer(r.first_audio_ms),
         SqlValue::integer(r.user_turns), SqlValue::integer(r.ai_responses),
         SqlValue::integer(r.interruptions), SqlValue::text(r.tool_calls_json),
         SqlValue::boolean(r.transfer_requested), SqlValue::text(r.transfer_trigger),
         SqlValue::text(r.transfer_result), SqlValue::integer(r.transfer_attempts),
         SqlValue::text(r.transfer_method), SqlValue::text(r.codec),
         SqlValue::integer(r.rx_packets), SqlValue::integer(r.tx_packets),
         SqlValue::integer(r.rx_lost), SqlValue::real(r.jitter_ms),
         SqlValue::text(r.summary_json), SqlValue::text(r.id)},
        error);
}

bool CallRecordRepository::get(const std::string& id, CallRecord& out) {
    auto rows = db_.query_rows(
        std::string("SELECT ") + kSelectColumns +
            " FROM call_records r LEFT JOIN contacts c ON c.id = r.contact_id WHERE r.id = ?;",
        {SqlValue::text(id)});
    if (rows.empty() || rows[0].size() < kColumnCount) return false;
    out = row_to_record(rows[0]);
    return true;
}

bool CallRecordRepository::get_by_call_id(const std::string& sip_call_id, CallRecord& out) {
    auto rows = db_.query_rows(
        std::string("SELECT ") + kSelectColumns +
            " FROM call_records r LEFT JOIN contacts c ON c.id = r.contact_id WHERE r.call_id = ? "
            "ORDER BY r.started_at DESC LIMIT 1;",
        {SqlValue::text(sip_call_id)});
    if (rows.empty() || rows[0].size() < kColumnCount) return false;
    out = row_to_record(rows[0]);
    return true;
}

std::string CallRecordRepository::build_where(const CallRecordQuery& q, SqlParams& params) const {
    std::string where = " WHERE 1=1";
    if (q.filter == "in") {
        where += " AND r.direction = 'in'";
    } else if (q.filter == "out") {
        where += " AND r.direction = 'out'";
    } else if (q.filter == "missed") {
        where += " AND r.direction = 'in' AND r.result IN ('missed','rejected')";
    } else if (q.filter == "ai") {
        where += " AND r.ai_involved = 1";
    }
    if (!q.search.empty()) {
        where += " AND (r.number LIKE ? OR r.id LIKE ? OR r.call_id LIKE ? OR COALESCE(c.name,'') LIKE ?)";
        const std::string like = "%" + q.search + "%";
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
    }
    if (q.from_ms > 0) {
        where += " AND r.started_at >= ?";
        params.push_back(SqlValue::integer(q.from_ms));
    }
    if (q.to_ms > 0) {
        where += " AND r.started_at <= ?";
        params.push_back(SqlValue::integer(q.to_ms));
    }
    return where;
}

std::vector<CallRecord> CallRecordRepository::list(const CallRecordQuery& q) {
    SqlParams params;
    const std::string where = build_where(q, params);
    params.push_back(SqlValue::integer(q.limit > 0 ? q.limit : 50));
    params.push_back(SqlValue::integer(q.offset < 0 ? 0 : q.offset));
    const std::string sql = std::string("SELECT ") + kSelectColumns +
                            " FROM call_records r LEFT JOIN contacts c ON c.id = r.contact_id" +
                            where + " ORDER BY r.started_at " +
                            (q.descending ? "DESC" : "ASC") + ", r.id DESC LIMIT ? OFFSET ?;";
    auto rows = db_.query_rows(sql, params);
    std::vector<CallRecord> out;
    out.reserve(rows.size());
    for (const auto& row : rows) {
        if (row.size() >= kColumnCount) out.push_back(row_to_record(row));
    }
    return out;
}

int CallRecordRepository::count(const CallRecordQuery& q) {
    SqlParams params;
    const std::string where = build_where(q, params);
    const std::string sql =
        "SELECT COUNT(*) FROM call_records r LEFT JOIN contacts c ON c.id = r.contact_id" + where +
        ";";
    return static_cast<int>(db_.query_int(sql, params));
}

int CallRecordRepository::count_by_number(const std::string& number) {
    if (number.empty()) return 0;
    return static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM call_records WHERE number = ?;",
                      {SqlValue::text(number)}));
}

std::vector<CallRecord> CallRecordRepository::recent(int limit) {
    CallRecordQuery q;
    q.limit = limit;
    return list(q);
}

TodayStats CallRecordRepository::stats_today(int64_t now_ms) {
    TodayStats stats;
    const int64_t day_start = start_of_day_local(now_ms);
    auto rows = db_.query_rows(
        "SELECT direction, result, duration_sec FROM call_records WHERE started_at >= ? AND "
        "started_at < ?;",
        {SqlValue::integer(day_start), SqlValue::integer(day_start + 86400000LL)});
    int connected = 0;
    int64_t dur_sum = 0;
    for (const auto& row : rows) {
        const std::string direction = row[0].as_text();
        const std::string result = row[1].as_text();
        const int dur = static_cast<int>(row[2].as_int());
        const bool is_connected = dur > 0 || result == "answered" || result == "ai_done" ||
                                  result == "transferred";
        if (direction == "out") {
            ++stats.outbound_count;
            if (is_connected) ++connected;
        }
        if (is_connected) {
            ++stats.connected_count;
            dur_sum += dur;
        }
    }
    if (stats.outbound_count > 0) {
        stats.answer_rate_percent =
            static_cast<int>((connected * 100 + stats.outbound_count / 2) / stats.outbound_count);
    }
    if (stats.connected_count > 0) {
        stats.avg_duration_sec = static_cast<int>(dur_sum / stats.connected_count);
    }
    return stats;
}

bool CallRecordRepository::update_transcript_status(const std::string& id,
                                                    const std::string& status) {
    return db_.exec("UPDATE call_records SET transcript_status = ? WHERE id = ?;",
                    {SqlValue::text(status), SqlValue::text(id)});
}

bool CallRecordRepository::update_mail_status(const std::string& id, const std::string& status) {
    return db_.exec("UPDATE call_records SET mail_status = ? WHERE id = ?;",
                    {SqlValue::text(status), SqlValue::text(id)});
}

bool CallRecordRepository::attach_recording(const std::string& id, const std::string& recording_id) {
    return db_.exec("UPDATE call_records SET recording_id = ? WHERE id = ?;",
                    {SqlValue::text(recording_id), SqlValue::text(id)});
}

int CallRecordRepository::recover_interrupted() {
    std::string err;
    db_.exec(
        "UPDATE call_records SET outcome='interrupted', end_reason='process_restart', "
        "result='failed', failure_stage='cleanup', duration_sec=0 "
        "WHERE ended_at = 0 AND outcome != 'interrupted';",
        {}, &err);
    return db_.changes();
}

std::string CallRecordRepository::csv_safe(const std::string& cell) {
    std::string out = cell;
    // 防公式注入：= + - @ 以及 tab/CR 开头的单元格加前缀 '
    if (!out.empty()) {
        const char c = out[0];
        if (c == '=' || c == '+' || c == '-' || c == '@' || c == '\t' || c == '\r') {
            out = "'" + out;
        }
    }
    // CSV 引号转义
    bool need_quote = out.find_first_of(",\"\r\n") != std::string::npos;
    if (!need_quote) return out;
    std::string quoted = "\"";
    for (char c : out) {
        if (c == '"') quoted.push_back('"');
        quoted.push_back(c);
    }
    quoted.push_back('"');
    return quoted;
}

std::string CallRecordRepository::result_label(const std::string& result) {
    if (result == "ai_done") return "AI 完成";
    if (result == "answered") return "已接通";
    if (result == "unanswered") return "未接听";
    if (result == "missed") return "未接";
    if (result == "rejected") return "拒接";
    if (result == "failed") return "失败";
    if (result == "transferred") return "已转接";
    return result;
}

std::string CallRecordRepository::transcript_label(const std::string& status) {
    if (status == "done") return "已转写";
    if (status == "pending") return "待转写";
    if (status == "processing") return "转写中";
    if (status == "failed") return "转写失败";
    return "无转写";
}

std::string CallRecordRepository::fmt_time_local(int64_t ms) {
    if (ms <= 0) return "";
    return datetime_local(ms);
}

std::string CallRecordRepository::to_csv(const std::vector<CallRecord>& rows, bool mask_numbers) {
    std::string out;
    out += "\xEF\xBB\xBF";  // UTF-8 BOM，Excel 可直接打开
    out +=
        "通话ID,方向,联系人,号码,结果,时长(秒),开始时间,结束时间,线路,坐席,是否AI,转写状态,录音"
        "文件,录音保留至\r\n";
    for (const auto& r : rows) {
        const std::string number = mask_numbers && !r.number_masked.empty() ? r.number_masked
                                                                            : r.number;
        const std::string contact = r.contact_name.empty() ? "陌生号码" : r.contact_name;
        std::string line;
        line += csv_safe(r.id) + ",";
        line += csv_safe(r.direction == "in" ? "呼入" : "呼出") + ",";
        line += csv_safe(contact) + ",";
        line += csv_safe(number) + ",";
        line += csv_safe(result_label(r.result)) + ",";
        line += std::to_string(r.duration_sec) + ",";
        line += csv_safe(fmt_time_local(r.started_at)) + ",";
        line += csv_safe(fmt_time_local(r.ended_at)) + ",";
        line += csv_safe(r.account_id) + ",";
        line += csv_safe(r.agent_ext) + ",";
        line += std::string(r.ai_involved ? "是" : "否") + ",";
        line += csv_safe(transcript_label(r.transcript_status)) + ",";
        line += csv_safe(r.recording_id) + ",";
        line += csv_safe("");
        line += "\r\n";
        out += line;
    }
    return out;
}

}  // namespace calldesk
