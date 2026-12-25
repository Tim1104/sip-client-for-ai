// SPDX-License-Identifier: GPL-3.0-or-later
#include "mail/smtp_protocol.h"

#include <algorithm>
#include <cctype>

#include "core/crypto.h"

namespace calldesk::mail {

namespace {

std::string trim(const std::string& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

bool has_line_break(const std::string& s) {
    for (char c : s) {
        if (c == '\r' || c == '\n') return true;
    }
    return false;
}

std::string short_text(const std::string& s, size_t max_len = 120) {
    std::string t = trim(s);
    // 折叠连续空白，避免多行应答把换行带入单行错误文案
    std::string out;
    bool last_space = false;
    for (char c : t) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || uc == 0x7f) {
            if (!last_space) out.push_back(' ');
            last_space = true;
            continue;
        }
        out.push_back(c);
        last_space = (c == ' ');
    }
    if (out.size() > max_len) out = out.substr(0, max_len) + "…";
    return out;
}

}  // namespace

std::string smtp_extract_address(const std::string& header_value) {
    if (has_line_break(header_value)) return "";
    std::string v = trim(header_value);
    if (v.empty()) return "";
    const size_t lt = v.find('<');
    const size_t gt = v.find('>');
    if (lt != std::string::npos && gt != std::string::npos && gt > lt) {
        v = trim(v.substr(lt + 1, gt - lt - 1));
    } else if (lt != std::string::npos || gt != std::string::npos) {
        return "";  // 尖括号不配对
    }
    if (v.find_first_of(" \t") != std::string::npos) return "";
    if (!is_valid_email(v)) return "";
    return v;
}

std::string smtp_envelope_command(const char* verb, const std::string& address) {
    const std::string addr = smtp_extract_address(address);
    if (addr.empty()) return "";
    return std::string(verb) + ":<" + addr + ">\r\n";
}

std::string smtp_data_block(const std::string& mime) {
    // 1) 规范化为 CRLF 行尾（裸 \n 或裸 \r 都补成 \r\n）
    std::string norm;
    norm.reserve(mime.size() + mime.size() / 16 + 16);
    for (size_t i = 0; i < mime.size(); ++i) {
        const char c = mime[i];
        if (c == '\r') {
            if (i + 1 < mime.size() && mime[i + 1] == '\n') ++i;
            norm += "\r\n";
        } else if (c == '\n') {
            norm += "\r\n";
        } else {
            norm.push_back(c);
        }
    }
    // 2) 确保以 CRLF 结束
    if (norm.size() < 2 || norm.compare(norm.size() - 2, 2, "\r\n") != 0) {
        norm += "\r\n";
    }
    // 3) 逐行点透明：行首 '.' 双写
    std::string out;
    out.reserve(norm.size() + 16);
    bool line_start = true;
    for (char c : norm) {
        if (line_start && c == '.') out.push_back('.');
        out.push_back(c);
        line_start = (c == '\n');
    }
    // 4) 结束行
    out += ".\r\n";
    return out;
}

std::string smtp_auth_plain(const std::string& user, const std::string& pass) {
    std::string raw;
    raw.push_back('\0');
    raw += user;
    raw.push_back('\0');
    raw += pass;
    return base64_encode(raw);
}

std::string smtp_auth_login_user(const std::string& user) { return base64_encode(user); }
std::string smtp_auth_login_pass(const std::string& pass) { return base64_encode(pass); }

SmtpReplyLine smtp_parse_reply_line(const std::string& raw_line) {
    SmtpReplyLine r;
    std::string line = raw_line;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.size() < 3) {
        r.text = line;
        return r;
    }
    bool digits = true;
    for (int i = 0; i < 3; ++i) {
        if (line[i] < '0' || line[i] > '9') {
            digits = false;
            break;
        }
    }
    if (!digits) {
        r.text = line;
        return r;
    }
    r.code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
    r.has_code = true;
    if (line.size() > 3) {
        if (line[3] == '-') {
            r.more = true;
            r.text = line.substr(4);
        } else if (line[3] == ' ') {
            r.text = line.substr(4);
        } else {
            r.text = line.substr(3);
        }
    }
    return r;
}

bool smtp_rcpt_accepted(int code) { return code == 250 || code == 251; }

MailSendResult smtp_error_result(int code, const std::string& reply_text,
                                 const std::string& stage) {
    MailSendResult r;
    r.ok = false;
    const std::string text = short_text(reply_text);
    const std::string suffix = text.empty() ? std::string() : ("：" + text);
    if (stage == "auth" || code == 530 || code == 534 || code == 535 || code == 538) {
        r.error_code = "auth";
        r.error_text = code > 0 ? ("认证失败，请检查发件邮箱与授权码（" + std::to_string(code) + suffix + "）")
                                : ("认证失败，请检查发件邮箱与授权码" + suffix);
    } else if (code == 421 || code == 450 || code == 451 || code == 452) {
        r.error_code = "network";
        r.error_text = "SMTP 服务暂时不可用（" + std::to_string(code) + suffix + "）";
    } else if (code >= 500) {
        r.error_code = "rejected";
        r.error_text = "SMTP 拒绝接收（" + std::to_string(code) + suffix + "）";
    } else {
        r.error_code = "smtp";
        r.error_text = "SMTP 返回错误（" + std::to_string(code) + suffix + "）";
    }
    return r;
}

MailSendResult smtp_io_error(const std::string& error_code, const std::string& detail,
                             const std::string& stage) {
    MailSendResult r;
    r.ok = false;
    r.error_code = error_code;
    const std::string suffix = detail.empty() ? std::string() : ("（" + detail + "）");
    if (error_code == "timeout") {
        r.error_text = (stage == "connect" ? "连接 SMTP 服务器超时" : "SMTP 服务器响应超时") + suffix;
    } else if (error_code == "tls") {
        r.error_text = "TLS 握手或证书校验失败" + suffix;
    } else {
        r.error_text = "无法连接到 SMTP 服务器" + suffix;
    }
    return r;
}

}  // namespace calldesk::mail
