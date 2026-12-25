// SPDX-License-Identifier: GPL-3.0-or-later
// M5 测试：邮件配置/收件人解析、三种内容档模板与 MIME、队列（摘要等待/60s 超时降级/重试 2 次/失败终态/
// 测试邮件/统计与 Toast 后缀）。
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/crypto.h"
#include "core/format.h"
#include "core/time_util.h"
#include "mail/mail_message.h"
#include "mail/mail_service.h"
#include "mail/smtp_protocol.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::mail;

namespace {

uint32_t g_tmp = 0;

std::string tmp_file(const std::string& name) {
    const auto p = std::filesystem::temp_directory_path() /
                   ("calldesk-mail-" + std::to_string(++g_tmp) + "-" + name);
    return p.string();
}

CallRecord make_rec(const std::string& id, const std::string& number) {
    CallRecord r;
    r.id = id;
    r.call_id = "sip-" + id;
    r.direction = "in";
    r.number = number;
    r.number_masked = mask_phone(number);
    r.contact_name = "张伟";
    r.result = "ai_done";
    r.duration_sec = 42;
    r.ring_sec = 3;
    r.started_at = 1766628000000LL;
    r.ended_at = 1766628045000LL;
    r.ai_involved = true;
    r.ai_duration_sec = 30;
    r.recording_id = "rec-20261225-1000-01";
    r.transcript_status = "none";
    r.created_at = r.started_at;
    r.agent_ext = "8001";
    return r;
}

Transcript make_transcript(const std::string& call_id) {
    Transcript t;
    t.recording_id = "rec-20261225-1000-01";
    t.call_record_id = call_id;
    t.source = "ai_ws";
    t.updated_at = 1766628045000LL;
    t.segments.push_back({1.5, "customer", "我的身份证是 310101199001011234，手机 13800135621"});
    t.segments.push_back({4.0, "ai", "好的，已为您登记。"});
    t.summary.intent = "查询订单";
    t.summary.sentiment = "neutral";
    t.summary.key_points = {"客户询问<订单>状态", "已确认收货地址"};
    t.summary.follow_ups = {"明日回访"};
    t.summary.work_orders = {"WO-2026-001"};
    t.speaker_count = 2;
    return t;
}

struct MailFixture {
    Database db;
    SettingsStore settings{db};
    MemoryKeychain kc;
    CallRecordRepository records{db};
    TranscriptStore transcripts{db};
    MockMailSender sender;
    FakeClock clock;
    std::unique_ptr<MailService> svc;

    MailFixture() {
        db.open(":memory:");
        db.migrate();
        settings.load();
        svc = std::make_unique<MailService>(db, settings, kc, records, transcripts, sender, clock,
                                            "1.2.0");
    }

    void enable(const std::string& content = "summary", const std::string& retry = "2x1m",
                const std::string& to = "call-records@yunqi.example.com",
                const std::string& from = "calldesk@yunqi.example.com") {
        settings.set("mail.enabled", Json(true));
        settings.set("mail.to", Json(to));
        settings.set("mail.from", Json(from));
        settings.set("mail.content", Json(content));
        settings.set("mail.retry", Json(retry));
    }
    std::string mail_status(const std::string& call_id) {
        return db.query_rows("SELECT mail_status FROM call_records WHERE id = ?;",
                             {SqlValue::text(call_id)})[0][0].as_text();
    }
};

}  // namespace

TEST(mail_config_and_primitives) {
    // 收件人解析：英文/中文逗号与分号
    const auto r = parse_recipients(" a@x.com , b@y.com；c@z.com，d@w.com ; ");
    CHECK_EQ(r.size(), static_cast<size_t>(4));
    if (r.size() == 4) {
        CHECK_EQ(r[0], std::string("a@x.com"));
        CHECK_EQ(r[1], std::string("b@y.com"));
        CHECK_EQ(r[2], std::string("c@z.com"));
        CHECK_EQ(r[3], std::string("d@w.com"));
    }
    CHECK(parse_recipients(" , ; ").empty());
    CHECK(is_valid_email("call-records@yunqi.example.com"));
    CHECK(!is_valid_email("no-at-sign"));
    CHECK(!is_valid_email("a@b"));
    CHECK(!is_valid_email("a b@x.com"));
    CHECK(!is_valid_email("a@x..com"));
    CHECK(!is_valid_email("a@x.com\nBcc: evil@x.com"));

    // 配置默认值与非法值归一
    {
        Database db;
        db.open(":memory:");
        db.migrate();
        SettingsStore s{db};
        s.load();
        MailConfig c = MailConfig::load(s);
        CHECK(!c.enabled);
        CHECK_EQ(c.to.size(), static_cast<size_t>(1));
        CHECK_EQ(c.smtp_port, 465);
        CHECK_EQ(c.smtp_tls, std::string("ssl"));
        CHECK_EQ(c.content, std::string("summary"));
        CHECK_EQ(c.retry, std::string("2x1m"));
        CHECK_EQ(c.pass_ref, std::string("keychain://mail.smtp.pass"));
        s.set("mail.smtp_port", Json(587));
        s.set("mail.smtp_tls", Json("bogus"));
        s.set("mail.content", Json("weird"));
        s.set("mail.retry", Json("xx"));
        MailConfig c2 = MailConfig::load(s);
        CHECK_EQ(c2.smtp_tls, std::string("starttls"));
        CHECK_EQ(c2.content, std::string("summary"));
        CHECK_EQ(c2.retry, std::string("2x1m"));
        s.set("mail.smtp_port", Json(25));
        s.set("mail.smtp_tls", Json(""));
        CHECK_EQ(MailConfig::load(s).smtp_tls, std::string("plain"));
    }
    // base64 与日期、HTML 转义
    CHECK_EQ(base64_encode("Man", false), std::string("TWFu"));
    CHECK_EQ(base64_encode("Ma", false), std::string("TWE="));
    CHECK_EQ(base64_encode("M", false), std::string("TQ=="));
    CHECK_EQ(base64_encode("", false), std::string(""));
    {
        const std::string wrapped = base64_encode(std::string(100, 'a'), true);
        CHECK(wrapped.find("\r\n") != std::string::npos);
        // 解码往返
        std::string unwrapped;
        for (size_t i = 0; i < wrapped.size(); ++i) {
            if (wrapped[i] != '\r' && wrapped[i] != '\n') unwrapped += wrapped[i];
        }
        CHECK_EQ(base64_encode(std::string(100, 'a'), false), unwrapped);
    }
    // 1970-01-01 为周四；2026-12-25 为周五
    CHECK_EQ(rfc5322_date(0), std::string("Thu, 01 Jan 1970 00:00:00 +0000"));
    CHECK_EQ(rfc5322_date(1766628000000LL), std::string("Thu, 25 Dec 2025 02:00:00 +0000"));
    CHECK_EQ(html_escape("<a href=\"x\">&'"), std::string("&lt;a href=&quot;x&quot;&gt;&amp;&#39;"));
}

TEST(mail_templates_modes_and_mime) {
    Database db;
    db.open(":memory:");
    db.migrate();
    SettingsStore s{db};
    s.load();
    MailConfig cfg;
    cfg.from = "calldesk@yunqi.example.com";
    cfg.to = {"call-records@yunqi.example.com", "ops@yunqi.example.com"};
    CallRecord rec = make_rec("c-9f3a2e71", "13800135621");
    Transcript tr = make_transcript(rec.id);

    MailRenderContext ctx;
    ctx.record = rec;
    ctx.transcript = &tr;
    ctx.agent_name = "王蕾";
    ctx.account_line = "前台总机";
    ctx.now_ms = 1766628045000LL;
    ctx.mask = true;

    // 档位 1：仅摘要
    cfg.content = "summary";
    MailMessage m1 = render_call_mail(cfg, ctx);
    CHECK_EQ(m1.from_address, cfg.from);
    CHECK_EQ(m1.from_name, std::string("CallDesk AI"));
    CHECK_EQ(m1.to.size(), static_cast<size_t>(2));
    CHECK(m1.subject.find("[CallDesk] 通话记录 · 呼入 · 张伟 · 12-25 ") != std::string::npos);
    CHECK(m1.subject.find("· 00:42") != std::string::npos);
    CHECK(m1.text_body.find("坐席：王蕾") != std::string::npos);
    CHECK(m1.text_body.find("线路：前台总机") != std::string::npos);
    CHECK(m1.text_body.find("意图：查询订单") != std::string::npos);
    CHECK(m1.text_body.find("客户询问<订单>状态") != std::string::npos);
    CHECK(m1.text_body.find("WO-2026-001") != std::string::npos);
    CHECK(m1.text_body.find("转写全文") == std::string::npos);
    CHECK(m1.html_body.find("&lt;订单&gt;") != std::string::npos);
    CHECK(m1.html_body.find("370101199001011234") == std::string::npos);
    CHECK(m1.attachments.empty());
    // 号码脱敏（无联系人时）
    {
        CallRecord rec2 = rec;
        rec2.contact_name.clear();
        MailRenderContext c2 = ctx;
        c2.record = rec2;
        MailMessage m = render_call_mail(cfg, c2);
        CHECK(m.subject.find("138****5621") != std::string::npos);
        CHECK(m.subject.find("13800135621") == std::string::npos);
        c2.mask = false;
        CHECK(render_call_mail(cfg, c2).subject.find("13800135621") != std::string::npos);
    }
    // 档位 2：摘要 + 转写全文（展示层脱敏）
    cfg.content = "summary_transcript";
    MailMessage m2 = render_call_mail(cfg, ctx);
    CHECK(m2.text_body.find("转写全文") != std::string::npos);
    CHECK(m2.text_body.find("客户：") != std::string::npos);
    CHECK(m2.text_body.find("310101199001011234") == std::string::npos);
    CHECK(m2.text_body.find("3101**********1234") != std::string::npos);
    CHECK(m2.html_body.find("310101199001011234") == std::string::npos);
    // 摘要缺失（等待超时）注明
    ctx.summary_missing = true;
    ctx.transcript = nullptr;
    cfg.content = "summary";
    MailMessage m_missing = render_call_mail(cfg, ctx);
    CHECK(m_missing.text_body.find("转写摘要尚未生成") != std::string::npos);
    CHECK(m_missing.html_body.find("转写摘要尚未生成") != std::string::npos);
    ctx.summary_missing = false;
    ctx.transcript = &tr;

    // 档位 3：录音附件（小文件附加；超上限注明不附加）
    const std::string wav = tmp_file("rec.wav");
    {
        std::ofstream ofs(wav, std::ios::binary);
        ofs << "RIFFxxxxWAVEfmt ";
    }
    cfg.content = "summary_transcript_recording";
    MailRenderContext ctx3 = ctx;
    ctx3.recording_path = wav;
    MailMessage m3 = render_call_mail(cfg, ctx3);
    CHECK_EQ(m3.attachments.size(), static_cast<size_t>(1));
    if (!m3.attachments.empty()) {
        CHECK_EQ(m3.attachments[0].content_type, std::string("audio/wav"));
        CHECK_EQ(m3.attachments[0].data, std::string("RIFFxxxxWAVEfmt "));
        CHECK(m3.attachments[0].filename.find("rec.wav") != std::string::npos);
    }
    cfg.max_attachment_bytes = 4;
    MailMessage m3b = render_call_mail(cfg, ctx3);
    CHECK(m3b.attachments.empty());
    CHECK(m3b.text_body.find("超过 20 MB 大小上限") != std::string::npos ||
          m3b.text_body.find("未随邮件附上") != std::string::npos);
    ctx3.recording_path.clear();
    CHECK(render_call_mail(cfg, ctx3).text_body.find("无录音文件可附加") != std::string::npos);
    ctx3.recording_path = wav;

    // MIME 头与结构
    cfg.max_attachment_bytes = 20LL * 1024 * 1024;
    MailMessage em = render_call_mail(cfg, ctx3);
    em.message_id = "<abc@calldesk.local>";
    em.date_ms = 1766628000000LL;
    const std::string mime = build_mime(em);
    CHECK(mime.rfind("From: CallDesk AI <calldesk@yunqi.example.com>\r\n", 0) == 0);
    CHECK(mime.find("To: call-records@yunqi.example.com, ops@yunqi.example.com\r\n") !=
          std::string::npos);
    CHECK(mime.find("Subject: =?UTF-8?B?") != std::string::npos);
    CHECK(mime.find("Date: Thu, 25 Dec 2025 02:00:00 +0000\r\n") != std::string::npos);
    CHECK(mime.find("Message-ID: <abc@calldesk.local>\r\n") != std::string::npos);
    CHECK(mime.find("MIME-Version: 1.0") != std::string::npos);
    CHECK(mime.find("multipart/mixed") != std::string::npos);
    CHECK(mime.find("multipart/alternative") != std::string::npos);
    CHECK(mime.find("Content-Type: audio/wav") != std::string::npos);
    CHECK(mime.find("Content-Disposition: attachment; filename=\"") != std::string::npos);
    CHECK(mime.find(base64_encode("RIFFxxxxWAVEfmt ", false)) != std::string::npos);
    std::error_code ec;
    std::filesystem::remove(wav, ec);
    // Message-ID 每次唯一
    MailMessage em2 = render_call_mail(cfg, ctx3);
    CHECK(em2.message_id != m3.message_id);
    CHECK(em2.message_id.find("@calldesk.local>") == em2.message_id.size() - 16);
    // 测试邮件
    MailMessage tm = render_test_mail(cfg, "前台节点", "1.2.0", "已注册", 1766628000000LL);
    CHECK_EQ(tm.to.size(), static_cast<size_t>(1));
    CHECK_EQ(tm.to[0], std::string("call-records@yunqi.example.com"));
    CHECK_EQ(tm.subject, std::string("[CallDesk] SMTP 测试邮件 · 前台节点"));
    CHECK(tm.text_body.find("1.2.0") != std::string::npos);
    CHECK(tm.text_body.find("已注册") != std::string::npos);
    CHECK(tm.text_body.find("前台节点") != std::string::npos);
}

TEST(mail_queue_wait_timeout_and_success) {
    MailFixture f;
    const int64_t t0 = f.clock.now_ms();
    f.enable("summary", "2x1m", "a@x.com，b@y.com", "calldesk@yunqi.example.com");
    CallRecord rec = make_rec("c-1", "13800135621");
    rec.transcript_status = "pending";
    CHECK(f.records.insert(rec));
    CHECK(f.svc->enqueue_for_call(rec, t0));
    auto rows = f.svc->rows();
    CHECK_EQ(rows.size(), static_cast<size_t>(1));
    if (!rows.empty()) {
        CHECK_EQ(rows[0].status, std::string("waiting"));
        CHECK_EQ(rows[0].next_attempt_at, t0 + 60000);
    }
    CHECK_EQ(f.mail_status("c-1"), std::string("pending"));
    // 未到 60 s：不发送
    CHECK_EQ(f.svc->tick(t0 + 1000), 0);
    CHECK(f.sender.sent.empty());
    // 转写完成 → 立即释放并带摘要发送
    f.transcripts.save(make_transcript("c-1"));
    CHECK(f.svc->on_transcript_ready("c-1", t0 + 5000));
    CHECK_EQ(f.svc->tick(t0 + 5000), 1);
    CHECK_EQ(f.sender.sent.size(), static_cast<size_t>(1));
    if (!f.sender.sent.empty()) {
        CHECK_EQ(f.sender.sent[0].to.size(), static_cast<size_t>(2));
        CHECK(f.sender.sent[0].text_body.find("意图：查询订单") != std::string::npos);
        CHECK(f.sender.sent[0].text_body.find("转写全文") == std::string::npos);
    }
    CHECK_EQ(f.mail_status("c-1"), std::string("sent"));
    {
        auto rows2 = f.svc->rows();
        CHECK_EQ(rows2[0].status, std::string("sent"));
        CHECK(rows2[0].sent_at >= t0);
    }
    MailStats st = f.svc->stats(t0 + 5000);
    CHECK_EQ(st.today_sent, 1);
    CHECK_EQ(st.pending, 0);
    CHECK_EQ(st.failed, 0);
    CHECK_EQ(st.last_send_kind, std::string("call"));
    CHECK_EQ(f.svc->toast_suffix(), std::string("，通话记录已发送至 a@x.com、b@y.com"));

    // 第二个通话：摘要一直未就绪 → 60 s 超时发无摘要版并注明
    CallRecord rec2 = make_rec("c-2", "13900139000");
    rec2.transcript_status = "processing";
    CHECK(f.records.insert(rec2));
    CHECK(f.svc->enqueue_for_call(rec2, t0 + 10000));
    CHECK_EQ(f.svc->tick(t0 + 70000), 1);
    CHECK_EQ(f.sender.sent.size(), static_cast<size_t>(2));
    if (f.sender.sent.size() == 2) {
        CHECK(f.sender.sent[1].text_body.find("转写摘要尚未生成") != std::string::npos);
        CHECK(f.sender.sent[1].text_body.find("意图：查询订单") == std::string::npos);
    }
    st = f.svc->stats(t0 + 70000);
    CHECK_EQ(st.today_sent, 2);
    CHECK_EQ(f.mail_status("c-1"), std::string("sent"));
    // 三个收件人 Toast 后缀带“等”
    f.enable("summary", "2x1m", "a@x.com;b@y.com;c@z.com", "calldesk@yunqi.example.com");
    CallRecord rec3 = make_rec("c-3", "13700137000");
    CHECK(f.records.insert(rec3));
    CHECK(f.svc->enqueue_for_call(rec3, t0 + 80000));
    CHECK_EQ(f.svc->tick(t0 + 80000), 1);
    CHECK_EQ(f.svc->toast_suffix(), std::string("，通话记录已发送至 a@x.com、b@y.com 等"));
}

TEST(mail_queue_retry_failures_disabled_and_test_mail) {
    MailFixture f;
    const int64_t t0 = f.clock.now_ms();
    // 未开启：不入队、不发送、测试邮件不可用
    CallRecord rec0 = make_rec("c-off", "13800135621");
    CHECK(f.records.insert(rec0));
    std::string err;
    CHECK(!f.svc->enqueue_for_call(rec0, t0, &err));
    CHECK_EQ(err, std::string("disabled"));
    CHECK_EQ(f.svc->tick(t0), 0);
    CHECK_EQ(f.svc->send_test_mail("节点", "已注册", t0).error_code, std::string("disabled"));

    f.enable("summary", "2x1m", "a@x.com", "calldesk@yunqi.example.com");
    // 非法收件人拒绝入队
    {
        CallRecord bad = make_rec("c-bad", "13800135621");
        CHECK(f.records.insert(bad));
        f.settings.set("mail.to", Json("not-an-email"));
        std::string e2;
        CHECK(!f.svc->enqueue_for_call(bad, t0, &e2));
        CHECK_EQ(e2, std::string("invalid_recipient"));
        f.settings.set("mail.to", Json("a@x.com"));
    }
    // 失败重试 2 次间隔 1 分钟，第 3 次失败 → failed 终态
    CallRecord rec = make_rec("c-r1", "13800135621");
    CHECK(f.records.insert(rec));
    CHECK(f.svc->enqueue_for_call(rec, t0));
    f.sender.fail_remaining = 10;
    f.sender.fail_result = {false, "auth", "认证失败"};
    CHECK_EQ(f.svc->tick(t0), 1);
    auto rows = f.svc->rows();
    CHECK_EQ(rows[0].status, std::string("pending"));
    CHECK_EQ(rows[0].attempts, 1);
    CHECK(rows[0].next_attempt_at == t0 + 60000);
    CHECK(rows[0].last_error.find("auth") == 0);
    CHECK_EQ(f.mail_status("c-r1"), std::string("pending"));
    // 未到 1 分钟不重试
    CHECK_EQ(f.svc->tick(t0 + 59999), 0);
    {
        auto rows2 = f.svc->rows();
        CHECK_EQ(rows2[0].attempts, 1);
    }
    CHECK_EQ(f.svc->tick(t0 + 60000), 1);
    rows = f.svc->rows();
    CHECK_EQ(rows[0].attempts, 2);
    CHECK_EQ(rows[0].status, std::string("pending"));
    CHECK(rows[0].next_attempt_at == t0 + 120000);
    CHECK_EQ(f.svc->tick(t0 + 120000), 1);
    rows = f.svc->rows();
    CHECK_EQ(rows[0].status, std::string("failed"));
    CHECK_EQ(rows[0].attempts, 3);
    CHECK_EQ(f.mail_status("c-r1"), std::string("failed"));
    MailStats st = f.svc->stats(t0 + 120000);
    CHECK_EQ(st.failed, 1);
    CHECK(st.last_error.find("auth") != std::string::npos);
    // 终态后不再重试
    CHECK_EQ(f.svc->tick(t0 + 300000), 0);
    CHECK(f.sender.sent.empty());

    // 第 2 次失败后恢复成功
    f.sender.fail_remaining = 2;
    f.sender.fail_result = {false, "timeout", "连接超时"};
    CallRecord rec2 = make_rec("c-r2", "13900139000");
    CHECK(f.records.insert(rec2));
    CHECK(f.svc->enqueue_for_call(rec2, t0 + 1000));
    CHECK_EQ(f.svc->tick(t0 + 1000), 1);
    CHECK_EQ(f.svc->tick(t0 + 61000), 1);
    CHECK_EQ(f.svc->tick(t0 + 121000), 1);
    CHECK_EQ(f.sender.sent.size(), static_cast<size_t>(1));
    CHECK_EQ(f.mail_status("c-r2"), std::string("sent"));
    {
        auto rows2 = f.svc->rows();
        CHECK_EQ(rows2[1].status, std::string("sent"));
    }

    // 不重试策略：首次失败即终态
    f.enable("summary", "none", "a@x.com", "calldesk@yunqi.example.com");
    f.sender.fail_remaining = 1;
    CallRecord rec3 = make_rec("c-r3", "13700137000");
    CHECK(f.records.insert(rec3));
    CHECK(f.svc->enqueue_for_call(rec3, t0 + 200000));
    CHECK_EQ(f.svc->tick(t0 + 200000), 1);
    const auto r3 = f.db.query_rows(
        "SELECT status, attempts FROM mail_queue WHERE call_record_id='c-r3';");
    CHECK_EQ(r3[0][0].as_text(), std::string("failed"));
    CHECK_EQ(static_cast<int>(r3[0][1].as_int()), 1);

    // 测试邮件：失败返回错误；成功更新上次发送为“测试邮件”，不计入今日已发送
    f.enable("summary", "2x1m", "a@x.com", "calldesk@yunqi.example.com");
    const int today_before = f.svc->stats(t0 + 300000).today_sent;
    f.sender.fail_remaining = 1;
    f.sender.fail_result = {false, "tls", "TLS 失败"};
    MailSendResult tr = f.svc->send_test_mail("前台节点", "已注册", t0 + 300000);
    CHECK(!tr.ok);
    CHECK_EQ(tr.error_code, std::string("tls"));
    tr = f.svc->send_test_mail("前台节点", "已注册", t0 + 301000);
    CHECK(tr.ok);
    CHECK_EQ(f.sender.sent.back().subject, std::string("[CallDesk] SMTP 测试邮件 · 前台节点"));
    st = f.svc->stats(t0 + 301000);
    CHECK_EQ(st.today_sent, today_before);  // 测试邮件不改变今日已发送
    CHECK_EQ(st.last_send_kind, std::string("test"));
    CHECK(st.last_send_at > 0);
    CHECK_EQ(f.svc->toast_suffix(), std::string(""));  // 测试邮件不产生记录发送 Toast
    CHECK(!f.svc->test_mail_busy());
}

// ---- SMTP 协议纯逻辑（真实 QtSmtpSender 使用的信封/点透明/AUTH/应答分类）----
TEST(smtp_protocol_helpers) {
    // 地址提取：显示名形式、裸地址、CR/LF 注入与非法地址一律拒绝
    CHECK_EQ(smtp_extract_address("\"CallDesk AI\" <calldesk@yunqi.example.com>"),
             std::string("calldesk@yunqi.example.com"));
    CHECK_EQ(smtp_extract_address("  a@b.com "), std::string("a@b.com"));
    CHECK_EQ(smtp_extract_address("a@b.com\r\nBcc: evil@x.com"), std::string(""));
    CHECK_EQ(smtp_extract_address("not-an-email"), std::string(""));
    CHECK_EQ(smtp_extract_address("<a@b.com"), std::string(""));
    CHECK_EQ(smtp_extract_address("a@b.com>"), std::string(""));

    // 信封命令
    CHECK_EQ(smtp_envelope_command("MAIL FROM", "calldesk@yunqi.example.com"),
             std::string("MAIL FROM:<calldesk@yunqi.example.com>\r\n"));
    CHECK_EQ(smtp_envelope_command("RCPT TO", "bad\r\naddress"), std::string(""));

    // 点透明：统一 CRLF、行首 '.' 双写、结尾追加 "." 行
    const std::string block = smtp_data_block("Subject: t\n\nhello\n.dotline\n..two\nlast");
    CHECK_EQ(block, std::string("Subject: t\r\n\r\nhello\r\n..dotline\r\n...two\r\nlast\r\n.\r\n"));
    // 已经以 CRLF 结尾的正文不产生多余空行
    CHECK_EQ(smtp_data_block("a\r\nb\r\n"), std::string("a\r\nb\r\n.\r\n"));
    MailConfig mcfg;
    mcfg.enabled = true;
    mcfg.to = {"b@y.com"};
    mcfg.from = "a@x.com";
    mcfg.smtp_host = "smtp.x.com";
    const std::string mime = build_mime(render_test_mail(mcfg, "n", "1.0.0", "已注册", 1700000000000LL));
    const std::string mime_block = smtp_data_block(mime);
    CHECK(mime_block.size() >= mime.size() + 3);
    CHECK(mime_block.compare(mime_block.size() - 5, 5, "\r\n.\r\n") == 0);
    CHECK(mime_block.find("\r\n\r\n") != std::string::npos);  // MIME 头与正文之间保留空行
    // MIME 内部不得出现裸 LF（SMTP 要求 CRLF）
    bool bare_lf = false;
    for (size_t i = 0; i < mime_block.size(); ++i) {
        if (mime_block[i] == '\n' && (i == 0 || mime_block[i - 1] != '\r')) bare_lf = true;
    }
    CHECK(!bare_lf);

    // AUTH 编码：PLAIN = base64("\0user\0pass")，LOGIN 的用户/口令分别 base64
    CHECK_EQ(smtp_auth_plain("user@x.com", "p@ss"),
             calldesk::base64_encode(std::string("\0", 1) + "user@x.com" + std::string("\0", 1) + "p@ss"));
    CHECK_EQ(smtp_auth_login_user("user@x.com"), calldesk::base64_encode("user@x.com"));
    CHECK_EQ(smtp_auth_login_pass("p@ss"), calldesk::base64_encode("p@ss"));

    // 多行应答解析
    SmtpReplyLine l1 = smtp_parse_reply_line("250-mail.example.com\r\n");
    CHECK_EQ(l1.code, 250);
    CHECK(l1.has_code && l1.more);
    CHECK_EQ(l1.text, std::string("mail.example.com"));
    SmtpReplyLine l2 = smtp_parse_reply_line("250 AUTH PLAIN LOGIN");
    CHECK_EQ(l2.code, 250);
    CHECK(l2.has_code && !l2.more);
    CHECK_EQ(l2.text, std::string("AUTH PLAIN LOGIN"));
    SmtpReplyLine l3 = smtp_parse_reply_line("250");
    CHECK_EQ(l3.code, 250);
    CHECK(!l3.more);
    CHECK_EQ(l3.text, std::string(""));
    SmtpReplyLine l4 = smtp_parse_reply_line("garbage line");
    CHECK(!l4.has_code);
    CHECK_EQ(l4.code, 0);

    // RCPT 接受码
    CHECK(smtp_rcpt_accepted(250));
    CHECK(smtp_rcpt_accepted(251));
    CHECK(!smtp_rcpt_accepted(550));

    // 错误分类
    MailSendResult auth = smtp_error_result(535, "5.7.8 Authentication credentials invalid", "auth");
    CHECK(!auth.ok);
    CHECK_EQ(auth.error_code, std::string("auth"));
    CHECK(auth.error_text.find("认证失败") != std::string::npos);
    MailSendResult rej = smtp_error_result(550, "5.1.1 User unknown", "rcpt");
    CHECK_EQ(rej.error_code, std::string("rejected"));
    CHECK(rej.error_text.find("550") != std::string::npos);
    MailSendResult temp = smtp_error_result(451, "Try again later", "data");
    CHECK_EQ(temp.error_code, std::string("network"));
    MailSendResult tls = smtp_io_error("tls", "certificate rejected", "connect");
    CHECK_EQ(tls.error_code, std::string("tls"));
    CHECK(tls.error_text.find("TLS") != std::string::npos);
    MailSendResult to = smtp_io_error("timeout", "", "greeting");
    CHECK_EQ(to.error_code, std::string("timeout"));
    CHECK(to.error_text.find("超时") != std::string::npos);
    MailSendResult net = smtp_io_error("network", "Connection refused", "connect");
    CHECK_EQ(net.error_code, std::string("network"));
}
