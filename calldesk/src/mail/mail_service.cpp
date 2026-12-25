// SPDX-License-Identifier: GPL-3.0-or-later
#include "mail/mail_service.h"

#include "core/time_util.h"
#include "core/format.h"

namespace calldesk::mail {

namespace {

Json message_to_payload(const MailMessage& m) {
    Json p = Json::object();
    Json to = Json::array();
    for (const auto& a : m.to) to.push_back(Json(a));
    p["to"] = to;
    p["subject"] = Json(m.subject);
    p["text"] = Json(m.text_body);
    p["html"] = Json(m.html_body);
    p["message_id"] = Json(m.message_id);
    p["date_ms"] = Json(m.date_ms);
    Json atts = Json::array();
    for (const auto& a : m.attachments) {
        Json o = Json::object();
        o["filename"] = Json(a.filename);
        o["content_type"] = Json(a.content_type);
        o["data_b64"] = Json(base64_encode(a.data, false));
        atts.push_back(o);
    }
    p["attachments"] = atts;
    return p;
}

std::string base64_decode(const std::string& in) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    int buf = 0, bits = 0;
    for (char c : in) {
        const int v = val(c);
        if (v < 0) continue;
        buf = (buf << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((buf >> bits) & 0xff);
        }
    }
    return out;
}

}  // namespace

MailService::MailService(Database& db, SettingsStore& settings, Keychain& keychain,
                         CallRecordRepository& records, TranscriptStore& transcripts,
                         IMailSender& sender, Clock& clock, std::string app_version)
    : db_(db), settings_(settings), records_(records), transcripts_(transcripts),
      sender_(sender), app_version_(std::move(app_version)) {
    (void)keychain;
    (void)clock;
}

MailQueueRow MailService::row_from(const SqlRow& r) const {
    MailQueueRow row;
    row.id = r[0].as_int();
    row.call_record_id = r[1].as_text();
    row.status = r[2].as_text();
    row.attempts = static_cast<int>(r[3].as_int());
    row.last_error = r[4].as_text();
    row.payload = r[5].as_text();
    row.created_at = r[6].as_int();
    row.sent_at = r[7].as_int();
    row.next_attempt_at = r[8].as_int();
    return row;
}

MailQueueRow MailService::get_row(int64_t id) {
    const auto rows = db_.query_rows(
        "SELECT id, call_record_id, status, attempts, last_error, payload, created_at, sent_at, "
        "next_attempt_at FROM mail_queue WHERE id = ?;",
        {SqlValue::integer(id)});
    if (rows.empty()) return MailQueueRow{};
    return row_from(rows[0]);
}

std::vector<MailQueueRow> MailService::rows(int limit) {
    std::vector<MailQueueRow> out;
    const auto rs = db_.query_rows(
        "SELECT id, call_record_id, status, attempts, last_error, payload, created_at, sent_at, "
        "next_attempt_at FROM mail_queue ORDER BY id LIMIT ?;",
        {SqlValue::integer(limit)});
    for (const auto& r : rs) out.push_back(row_from(r));
    return out;
}

std::string MailService::recording_path_for(const std::string& recording_id) {
    if (recording_id.empty()) return std::string();
    const auto rows = db_.query_rows("SELECT file_path FROM recordings WHERE id = ?;",
                                     {SqlValue::text(recording_id)});
    return rows.empty() ? std::string() : rows[0][0].as_text();
}

std::string MailService::account_line_for(const CallRecord& rec) {
    if (rec.account_id.empty()) return std::string();
    const auto rows = db_.query_rows("SELECT name FROM accounts WHERE id = ?;",
                                     {SqlValue::text(rec.account_id)});
    if (rows.empty()) return rec.account_id;
    const std::string name = rows[0][0].as_text();
    return name.empty() ? rec.account_id : name;
}

bool MailService::enqueue_for_call(const CallRecord& rec, int64_t now_ms, std::string* error) {
    const MailConfig cfg = MailConfig::load(settings_);
    if (!cfg.enabled) {
        if (error) *error = "disabled";
        return false;
    }
    if (cfg.to.empty()) {
        if (error) *error = "no_recipient";
        return false;
    }
    for (const auto& addr : cfg.to) {
        if (!is_valid_email(addr)) {
            if (error) *error = "invalid_recipient";
            return false;
        }
    }
    if (!is_valid_email(cfg.from)) {
        if (error) *error = "invalid_sender";
        return false;
    }
    // 摘要未就绪（转写排队/处理中）→ waiting，60 s 后降级为无摘要版本
    const bool summary_pending =
        rec.transcript_status == "pending" || rec.transcript_status == "processing";
    const std::string status = summary_pending ? "waiting" : "pending";
    const int64_t next_attempt = summary_pending ? now_ms + 60000 : now_ms;
    const bool ok = db_.exec(
        "INSERT INTO mail_queue(call_record_id, status, attempts, last_error, payload, created_at, "
        "next_attempt_at) VALUES(?, ?, 0, '', '{}', ?, ?);",
        {SqlValue::text(rec.id), SqlValue::text(status), SqlValue::integer(now_ms),
         SqlValue::integer(next_attempt)});
    if (!ok) {
        if (error) *error = "enqueue_failed";
        return false;
    }
    records_.update_mail_status(rec.id, "pending");
    return true;
}

bool MailService::on_transcript_ready(const std::string& call_record_id, int64_t now_ms) {
    return db_.exec(
        "UPDATE mail_queue SET status = 'pending', next_attempt_at = ? "
        "WHERE call_record_id = ? AND status = 'waiting';",
        {SqlValue::integer(now_ms), SqlValue::text(call_record_id)});
}

Json MailService::render_payload(const MailQueueRow& row, const MailConfig& cfg, int64_t now_ms,
                                 bool* has_summary) {
    if (has_summary) *has_summary = false;
    CallRecord rec;
    if (!records_.get(row.call_record_id, rec)) return Json();
    MailRenderContext ctx;
    ctx.record = rec;
    ctx.now_ms = now_ms;
    ctx.mask = settings_.get_bool("privacy.mask_sensitive", true);
    ctx.agent_name = settings_.get_string("agent.display_name", "");
    ctx.agent_ext = rec.agent_ext;
    ctx.account_line = account_line_for(rec);
    if (cfg.content == "summary_transcript_recording") {
        ctx.recording_path = recording_path_for(rec.recording_id);
    }
    Transcript tr;
    const bool has_transcript =
        transcripts_.load_by_call_record(rec.id, tr) && rec.transcript_status == "done";
    if (has_transcript) {
        ctx.transcript = &tr;
        if (has_summary) *has_summary = true;
    } else {
        ctx.transcript = nullptr;
        ctx.summary_missing = true;
    }
    return message_to_payload(render_call_mail(cfg, ctx));
}

MailMessage MailService::message_from_payload(const Json& p) const {
    MailMessage m;
    m.from_address = MailConfig::load(settings_).from;
    if (const Json* to = p.find("to"); to && to->is_array()) {
        for (const Json& item : to->items()) {
            if (item.is_string()) m.to.push_back(item.as_string());
        }
    }
    const Json* subj = p.find("subject");
    if (subj && subj->is_string()) m.subject = subj->as_string();
    const Json* txt = p.find("text");
    if (txt && txt->is_string()) m.text_body = txt->as_string();
    const Json* html = p.find("html");
    if (html && html->is_string()) m.html_body = html->as_string();
    const Json* mid = p.find("message_id");
    if (mid && mid->is_string()) m.message_id = mid->as_string();
    const Json* dm = p.find("date_ms");
    if (dm && dm->is_int()) m.date_ms = dm->as_int();
    if (const Json* atts = p.find("attachments"); atts && atts->is_array()) {
        for (const Json& a : atts->items()) {
            if (!a.is_object()) continue;
            MailAttachment ma;
            const Json* fn = a.find("filename");
            const Json* ct = a.find("content_type");
            const Json* data = a.find("data_b64");
            if (fn && fn->is_string()) ma.filename = fn->as_string();
            if (ct && ct->is_string()) ma.content_type = ct->as_string();
            if (data && data->is_string()) ma.data = base64_decode(data->as_string());
            m.attachments.push_back(std::move(ma));
        }
    }
    return m;
}

void MailService::mark_sent(const MailQueueRow& row, const Json& payload, int64_t now_ms) {
    db_.exec(
        "UPDATE mail_queue SET status='sent', attempts=attempts+1, last_error='', payload=?, "
        "sent_at=? WHERE id=?;",
        {SqlValue::text(payload.dump()), SqlValue::integer(now_ms), SqlValue::integer(row.id)});
    records_.update_mail_status(row.call_record_id, "sent");
    settings_.set("mail.last_send_at", Json(static_cast<int64_t>(now_ms)));
    settings_.set("mail.last_send_kind", Json(std::string("call")));
    std::string to_text;
    if (const Json* to = payload.find("to"); to && to->is_array()) {
        int n = 0;
        for (const Json& t : to->items()) {
            if (!t.is_string()) continue;
            if (n) to_text += "、";
            to_text += t.as_string();
            ++n;
            if (n == 2) break;
        }
        if (to->size() > 2) to_text += " 等";
    }
    settings_.set("mail.last_send_to", Json(to_text));
}

void MailService::mark_failed_attempt(const MailQueueRow& row, const MailConfig& cfg,
                                      const std::string& error_code,
                                      const std::string& error_text, int64_t now_ms) {
    const int attempts = row.attempts + 1;
    const bool will_retry = cfg.retry == "2x1m" && attempts < 3;
    const std::string err_combined =
        error_code.empty() ? error_text : (error_code + ": " + error_text);
    if (will_retry) {
        db_.exec(
            "UPDATE mail_queue SET status='pending', attempts=?, last_error=?, next_attempt_at=? "
            "WHERE id=?;",
            {SqlValue::integer(attempts), SqlValue::text(err_combined),
             SqlValue::integer(now_ms + 60000), SqlValue::integer(row.id)});
        records_.update_mail_status(row.call_record_id, "pending");
    } else {
        db_.exec(
            "UPDATE mail_queue SET status='failed', attempts=?, last_error=? WHERE id=?;",
            {SqlValue::integer(attempts), SqlValue::text(err_combined), SqlValue::integer(row.id)});
        records_.update_mail_status(row.call_record_id, "failed");
        settings_.set("mail.last_error", Json(err_combined));
    }
}

void MailService::process_row(const MailQueueRow& row, const MailConfig& cfg, int64_t now_ms) {
    Json payload;
    bool has_summary = false;
    const bool reuse_payload = row.status == "pending" && row.attempts > 0 &&
                               !row.payload.empty() && row.payload != "{}" &&
                               Json::parse(row.payload, payload) && payload.is_object();
    if (!reuse_payload) {
        payload = render_payload(row, cfg, now_ms, &has_summary);
        if (!payload.is_object() || payload.size() == 0) {
            mark_failed_attempt(row, cfg, "record_missing", "通话记录不存在", now_ms);
            return;
        }
    }
    const MailMessage msg = message_from_payload(payload);
    const MailSendResult r = sender_.send(msg);
    if (r.ok) {
        mark_sent(row, payload, now_ms);
        return;
    }
    // 保存已渲染 payload，重试时不重新渲染（摘要版本在首次渲染时已固定）
    db_.exec("UPDATE mail_queue SET payload=? WHERE id=?;",
             {SqlValue::text(payload.dump()), SqlValue::integer(row.id)});
    mark_failed_attempt(row, cfg, r.error_code, r.error_text, now_ms);
}

int MailService::tick(int64_t now_ms) {
    const MailConfig cfg = MailConfig::load(settings_);
    if (!cfg.enabled || processing_) return 0;
    processing_ = true;
    struct Guard {
        bool& f;
        ~Guard() { f = false; }
    } guard{processing_};
    const auto rs = db_.query_rows(
        "SELECT id, call_record_id, status, attempts, last_error, payload, created_at, sent_at, "
        "next_attempt_at FROM mail_queue "
        "WHERE status IN ('waiting','pending') AND next_attempt_at <= ? ORDER BY id LIMIT 32;",
        {SqlValue::integer(now_ms)});
    int processed = 0;
    for (const auto& r : rs) {
        const MailQueueRow row = row_from(r);
        process_row(row, cfg, now_ms);
        ++processed;
    }
    return processed;
}

MailSendResult MailService::send_test_mail(const std::string& node_name,
                                           const std::string& line_status, int64_t now_ms) {
    MailSendResult out;
    if (test_busy_) {
        out.error_code = "busy";
        out.error_text = "测试邮件发送中，请稍候";
        return out;
    }
    const MailConfig cfg = MailConfig::load(settings_);
    if (!cfg.enabled) {
        out.error_code = "disabled";
        out.error_text = "邮件推送未启用";
        return out;
    }
    if (cfg.to.empty() || !is_valid_email(cfg.to.front())) {
        out.error_code = "invalid_recipient";
        out.error_text = "收件邮箱格式不正确";
        return out;
    }
    test_busy_ = true;
    const MailMessage msg = render_test_mail(cfg, node_name, app_version_, line_status, now_ms);
    const MailSendResult r = sender_.send(msg);
    test_busy_ = false;
    if (r.ok) {
        settings_.set("mail.last_send_at", Json(static_cast<int64_t>(now_ms)));
        settings_.set("mail.last_send_kind", Json(std::string("test")));
        settings_.set("mail.last_send_to", Json(cfg.to.front()));
    }
    return r;
}

MailStats MailService::stats(int64_t now_ms) {
    MailStats s;
    const int64_t sod = start_of_day_local(now_ms);
    s.today_sent = static_cast<int>(db_.query_int(
        "SELECT COUNT(*) FROM mail_queue WHERE status='sent' AND sent_at >= ? AND sent_at < ?;",
        {SqlValue::integer(sod), SqlValue::integer(sod + 86400000LL)}));
    s.pending = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM mail_queue WHERE status='pending';"));
    s.waiting = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM mail_queue WHERE status='waiting';"));
    s.failed = static_cast<int>(
        db_.query_int("SELECT COUNT(*) FROM mail_queue WHERE status='failed';"));
    s.last_send_at = settings_.get_int("mail.last_send_at", 0);
    s.last_send_kind = settings_.get_string("mail.last_send_kind", "");
    s.last_error = settings_.get_string("mail.last_error", "");
    return s;
}

std::string MailService::toast_suffix() const {
    const std::string to = settings_.get_string("mail.last_send_to", "");
    const std::string kind = settings_.get_string("mail.last_send_kind", "");
    if (kind != "call" || to.empty()) return std::string();
    return "，通话记录已发送至 " + to;
}

}  // namespace calldesk::mail
