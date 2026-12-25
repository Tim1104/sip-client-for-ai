// SPDX-License-Identifier: GPL-3.0-or-later
// 邮件推送队列（PRD 7.5 / 6.10.5）：持久化队列、摘要等待与 60 s 超时降级、失败重试 2 次间隔 1 分钟、
// 测试邮件、统计（今日已发送/上次发送）与 Toast 后缀。SMTP 传输抽象为 IMailSender（测试用 Mock）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/time_util.h"
#include "mail/mail_message.h"
#include "records/call_record_repository.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"
#include "transcription/transcript_store.h"

namespace calldesk::mail {

struct MailSendResult {
    bool ok = false;
    std::string error_code;  // auth | timeout | tls | network | rejected | ""
    std::string error_text;  // 中文原因（UI/日志）
};

class IMailSender {
public:
    virtual ~IMailSender() = default;
    virtual MailSendResult send(const MailMessage& msg) = 0;
    // 真实 SMTP 传输在发送时读取配置与钥匙串（Mock 忽略）
    virtual void attach(SettingsStore& settings, Keychain& keychain) {
        (void)settings;
        (void)keychain;
    }
};

// 测试 / 演示用 Mock：记录已发送邮件，可注入连续失败
class MockMailSender : public IMailSender {
public:
    std::vector<MailMessage> sent;
    std::vector<std::string> sent_mime;
    int fail_remaining = 0;
    MailSendResult fail_result{false, "network", "连接超时"};
    bool build_mime_on_send = true;

    MailSendResult send(const MailMessage& msg) override {
        if (fail_remaining > 0) {
            --fail_remaining;
            return fail_result;
        }
        if (build_mime_on_send) sent_mime.push_back(build_mime(msg));
        sent.push_back(msg);
        MailSendResult r;
        r.ok = true;
        return r;
    }
};

struct MailQueueRow {
    int64_t id = 0;
    std::string call_record_id;
    std::string status;  // waiting | pending | sent | failed
    int attempts = 0;
    std::string last_error;
    std::string payload;
    int64_t created_at = 0;
    int64_t sent_at = 0;
    int64_t next_attempt_at = 0;
};

struct MailStats {
    int today_sent = 0;
    int pending = 0;
    int waiting = 0;
    int failed = 0;
    int64_t last_send_at = 0;
    std::string last_send_kind;  // call | test | ""
    std::string last_error;
};

class MailService {
public:
    MailService(Database& db, SettingsStore& settings, Keychain& keychain,
                CallRecordRepository& records, TranscriptStore& transcripts, IMailSender& sender,
                Clock& clock, std::string app_version = "1.0.0");

    // 通话结束入队：开启且收件人合法才入队；摘要未就绪进入 waiting（60 s 超时后发无摘要版）
    bool enqueue_for_call(const CallRecord& rec, int64_t now_ms, std::string* error = nullptr);
    // 转写完成后立即释放该记录的等待邮件
    bool on_transcript_ready(const std::string& call_record_id, int64_t now_ms);
    // 推进到期队列（等待超时、发送、重试），返回处理条数
    int tick(int64_t now_ms);

    // 测试邮件：仅开启时可用；向第一个收件人发送，更新上次发送=测试邮件（不计入今日已发送）
    MailSendResult send_test_mail(const std::string& node_name, const std::string& line_status,
                                  int64_t now_ms);
    bool test_mail_busy() const { return test_busy_; }

    MailStats stats(int64_t now_ms);
    // 结束通话 Toast 追加文案：`，通话记录已发送至 <前两个收件人>`；无则空
    std::string toast_suffix() const;
    // 供测试/诊断查询队列
    std::vector<MailQueueRow> rows(int limit = 100);

private:
    MailQueueRow row_from(const SqlRow& r) const;
    MailQueueRow get_row(int64_t id);
    Json render_payload(const MailQueueRow& row, const MailConfig& cfg, int64_t now_ms,
                        bool* has_summary);
    MailMessage message_from_payload(const Json& p) const;
    void process_row(const MailQueueRow& row, const MailConfig& cfg, int64_t now_ms);
    void mark_sent(const MailQueueRow& row, const Json& payload, int64_t now_ms);
    void mark_failed_attempt(const MailQueueRow& row, const MailConfig& cfg,
                             const std::string& error_code, const std::string& error_text,
                             int64_t now_ms);
    std::string recording_path_for(const std::string& recording_id);
    std::string account_line_for(const CallRecord& rec);

    Database& db_;
    SettingsStore& settings_;
    CallRecordRepository& records_;
    TranscriptStore& transcripts_;
    IMailSender& sender_;
    std::string app_version_;
    bool test_busy_ = false;
    bool processing_ = false;  // 防止同步发送期间的嵌套事件循环重入 tick/测试发送
};

}  // namespace calldesk::mail
