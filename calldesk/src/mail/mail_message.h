// SPDX-License-Identifier: GPL-3.0-or-later
// 邮件配置、模板渲染（PRD 7.5）与 MIME 组装（HTML + 纯文本兜底 + 录音附件）。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "records/call_record.h"
#include "storage/settings.h"
#include "transcription/transcript_store.h"

namespace calldesk::mail {

struct MailConfig {
    bool enabled = false;
    std::vector<std::string> to;
    std::string from;
    std::string smtp_host;
    int smtp_port = 465;
    std::string smtp_tls = "ssl";  // ssl | starttls | plain
    std::string pass_ref = "keychain://mail.smtp.pass";
    std::string content = "summary";  // summary | summary_transcript | summary_transcript_recording
    std::string retry = "2x1m";       // 2x1m | none
    int64_t max_attachment_bytes = 20LL * 1024 * 1024;  // Q30 建议：> 20 MB 不附加

    static MailConfig load(SettingsStore& settings);
};

// 收件人解析：支持英文逗号、中文逗号、分号；返回去空白后的列表
std::vector<std::string> parse_recipients(const std::string& raw);
bool is_valid_email(const std::string& s);

struct MailAttachment {
    std::string filename;
    std::string content_type = "application/octet-stream";
    std::string data;  // 原始字节
};

struct MailMessage {
    std::string from_address;
    std::string from_name = "CallDesk AI";
    std::vector<std::string> to;
    std::string subject;
    std::string text_body;
    std::string html_body;
    std::string message_id;
    int64_t date_ms = 0;
    std::vector<MailAttachment> attachments;

    std::string to_header() const;
};

struct MailRenderContext {
    CallRecord record;
    const Transcript* transcript = nullptr;  // 可空（无转写/尚未就绪）
    bool summary_missing = false;            // 超时无摘要时注明
    std::string agent_name;
    std::string agent_ext;
    std::string account_line;
    std::string recording_path;
    bool mask = true;  // 号码/敏感信息脱敏（展示层）
    int64_t now_ms = 0;
};

MailMessage render_call_mail(const MailConfig& config, const MailRenderContext& ctx);
MailMessage render_test_mail(const MailConfig& config, const std::string& node_name,
                             const std::string& app_version, const std::string& line_status,
                             int64_t now_ms);

// base64（无换行）；wrap_lines=true 时每 76 字符换行（CRLF）
std::string base64_encode(const std::string& data, bool wrap_lines = false);
std::string rfc5322_date(int64_t ms);
std::string html_escape(const std::string& s);
// 完整 MIME 报文（CRLF 行结束）
std::string build_mime(const MailMessage& msg);

}  // namespace calldesk::mail
