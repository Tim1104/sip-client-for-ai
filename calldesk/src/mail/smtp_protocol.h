// SPDX-License-Identifier: GPL-3.0-or-later
// SMTP 协议纯逻辑（PRD 6.10.5）：地址解析与信封、CRLF 规范化与点透明（dot-stuffing）、
// AUTH PLAIN/LOGIN 编码、多行应答解析与错误分类。真实 TLS 传输见 ui/qt_smtp_sender_qt.cpp。
#pragma once

#include <string>

#include "mail/mail_service.h"

namespace calldesk::mail {

// 从 "\"显示名\" <a@b>" 或 "a@b" 中提取裸邮箱地址；含 CR/LF 或格式非法返回空串
std::string smtp_extract_address(const std::string& header_value);

// 信封命令：MAIL FROM:<addr> / RCPT TO:<addr>（地址非法返回空串）
std::string smtp_envelope_command(const char* verb, const std::string& address);

// DATA 正文：统一为 CRLF、行首 '.' 双写、以 "\r\n.\r\n" 结束（包含结束行）
std::string smtp_data_block(const std::string& mime);

// AUTH PLAIN 初始应答（"\0user\0pass" 的 base64）；AUTH LOGIN 两步应答（user / pass 的 base64）
std::string smtp_auth_plain(const std::string& user, const std::string& pass);
std::string smtp_auth_login_user(const std::string& user);
std::string smtp_auth_login_pass(const std::string& pass);

// 单行应答解析（入参不含 CRLF）："250-..." 续行 more=true；"250 ..." / "250" 结束行
struct SmtpReplyLine {
    int code = 0;
    bool has_code = false;
    bool more = false;
    std::string text;
};
SmtpReplyLine smtp_parse_reply_line(const std::string& line);

// RCPT TO 被接受的状态码（250 / 251）
bool smtp_rcpt_accepted(int code);

// SMTP 应答 → 发送结果（error_code: auth | timeout | tls | network | rejected | smtp）
MailSendResult smtp_error_result(int code, const std::string& reply_text,
                                 const std::string& stage);

// 网络 / 超时 / TLS 等无应答错误 → 发送结果（error_code: timeout | tls | network）
MailSendResult smtp_io_error(const std::string& error_code, const std::string& detail,
                             const std::string& stage);

}  // namespace calldesk::mail
