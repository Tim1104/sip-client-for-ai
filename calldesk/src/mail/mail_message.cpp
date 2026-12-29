// SPDX-License-Identifier: GPL-3.0-or-later
#include "mail/mail_message.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "core/crypto.h"
#include "core/format.h"
#include "core/rules/config_rules.h"
#include "core/time_util.h"

namespace calldesk::mail {

namespace {

std::string trim_copy(const std::string& s) { return rules::trim(s); }

std::string result_label(const std::string& r) {
    if (r == "answered") return "已接听";
    if (r == "ai_done") return "AI 接待完成";
    if (r == "transferred") return "已转接";
    if (r == "missed") return "未接听";
    if (r == "rejected") return "已拒接";
    if (r == "busy") return "占线";
    if (r == "failed") return "失败";
    if (r == "interrupted") return "已中断";
    return r.empty() ? std::string("—") : r;
}

std::string direction_label(const std::string& d) { return d == "out" ? "呼出" : "呼入"; }

std::string join_lines(const std::vector<std::string>& v, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

std::string body_plain(const MailRenderContext& ctx, const std::string& peer, const std::string& when,
                       bool with_transcript, const std::string& attach_note) {
    const CallRecord& r = ctx.record;
    std::string s;
    s += "CallDesk AI 通话记录\r\n";
    s += "坐席：" + (ctx.agent_name.empty() ? std::string("—") : ctx.agent_name);
    if (!ctx.agent_ext.empty()) s += "（" + ctx.agent_ext + "）";
    s += "\r\n";
    s += "线路：" + (ctx.account_line.empty() ? std::string("—") : ctx.account_line) + "\r\n";
    s += "通话 ID：" + r.id + "\r\n\r\n";
    s += "方向：" + direction_label(r.direction) + "\r\n";
    s += "联系人/号码：" + peer + "\r\n";
    s += "结果：" + result_label(r.result) + "\r\n";
    s += "开始时间：" + when + "\r\n";
    if (r.ended_at > 0) s += "结束时间：" + datetime_local(r.ended_at) + "\r\n";
    s += "通话时长：" + format_duration(r.duration_sec) + "\r\n";
    s += "AI 参与：" + std::string(r.ai_involved ? "是" : "否") + "，AI 时长 " +
         format_duration(r.ai_duration_sec) + "\r\n";
    s += "录音编号：" + (r.recording_id.empty() ? std::string("—") : r.recording_id) + "\r\n";
    s += "转写状态：" + r.transcript_status + "\r\n";
    if (!r.transfer_target.empty()) s += "转接目标：" + r.transfer_target + "\r\n";
    s += "\r\nAI 摘要：\r\n";
    if (ctx.summary_missing || !ctx.transcript) {
        s += "（转写摘要尚未生成，本邮件不含 AI 摘要）\r\n";
    } else {
        const TranscriptSummary& sm = ctx.transcript->summary;
        s += "意图：" + (sm.intent.empty() ? std::string("—") : sm.intent) + "\r\n";
        s += "情绪：" + (sm.sentiment.empty() ? std::string("—") : sm.sentiment) + "\r\n";
        s += "关键信息：" + (sm.key_points.empty() ? std::string("—") : join_lines(sm.key_points, "；")) +
             "\r\n";
        s += "后续跟进：" + (sm.follow_ups.empty() ? std::string("—") : join_lines(sm.follow_ups, "；")) +
             "\r\n";
        s += "工单号：" + (sm.work_orders.empty() ? std::string("—") : join_lines(sm.work_orders, "；")) +
             "\r\n";
    }
    if (with_transcript) {
        s += "\r\n转写全文：\r\n";
        if (!ctx.transcript || ctx.transcript->segments.empty()) {
            s += "（暂无转写内容）\r\n";
        } else {
            for (const auto& seg : ctx.transcript->segments) {
                const std::string text =
                    ctx.mask ? mask_sensitive_text(seg.text) : seg.text;
                int sec = seg.t;
                if (sec < 0) sec = 0;
                char tbuf[16];
                std::snprintf(tbuf, sizeof(tbuf), "[%02d:%02d] ", sec / 60, sec % 60);
                s += std::string(tbuf) + speaker_label(seg.speaker) + "：" + text + "\r\n";
            }
        }
    }
    if (!attach_note.empty()) s += "\r\n" + attach_note + "\r\n";
    return s;
}

std::string body_html(const MailRenderContext& ctx, const std::string& peer, const std::string& when,
                      bool with_transcript, const std::string& attach_note) {
    const CallRecord& r = ctx.record;
    std::string h;
    h += "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>CallDesk AI 通话记录</title>"
         "</head><body style=\"font-family:-apple-system,Segoe UI,Microsoft YaHei,sans-serif;"
         "color:#0f172a;background:#f3f6fb;padding:24px;\">";
    h += "<div style=\"max-width:720px;margin:0 auto;background:#fff;border-radius:14px;"
         "padding:24px;\">";
    h += "<h2 style=\"margin:0 0 12px;font-size:18px;\">CallDesk AI 通话记录</h2>";
    h += "<p style=\"color:#64748b;font-size:13px;margin:0 0 16px;\">坐席：" +
         html_escape(ctx.agent_name.empty() ? std::string("—") : ctx.agent_name) +
         (ctx.agent_ext.empty() ? std::string() : "（" + html_escape(ctx.agent_ext) + "）") +
         " · 线路：" + html_escape(ctx.account_line.empty() ? std::string("—") : ctx.account_line) +
         " · 通话 ID：" + html_escape(r.id) + "</p>";
    h += "<table style=\"width:100%;border-collapse:collapse;font-size:13px;\">";
    auto row = [&h](const std::string& k, const std::string& v) {
        h += "<tr><td style=\"padding:6px 8px;color:#64748b;width:140px;border-bottom:1px solid #e2e8f0;\">" +
             html_escape(k) + "</td><td style=\"padding:6px 8px;border-bottom:1px solid #e2e8f0;\">" +
             html_escape(v) + "</td></tr>";
    };
    row("方向", direction_label(r.direction));
    row("联系人/号码", peer);
    row("结果", result_label(r.result));
    row("开始时间", when);
    if (r.ended_at > 0) row("结束时间", datetime_local(r.ended_at));
    row("通话时长", format_duration(r.duration_sec));
    row("AI 参与", std::string(r.ai_involved ? "是" : "否") + "（" +
                       format_duration(r.ai_duration_sec) + "）");
    row("录音编号", r.recording_id.empty() ? std::string("—") : r.recording_id);
    row("转写状态", r.transcript_status);
    if (!r.transfer_target.empty()) row("转接目标", r.transfer_target);
    h += "</table>";
    h += "<h3 style=\"font-size:15px;margin:20px 0 8px;\">AI 摘要</h3>";
    if (ctx.summary_missing || !ctx.transcript) {
        h += "<p style=\"font-size:13px;color:#b45309;\">（转写摘要尚未生成，本邮件不含 AI 摘要）</p>";
    } else {
        const TranscriptSummary& sm = ctx.transcript->summary;
        std::string list;
        for (const auto& k : sm.key_points) list += "<li>" + html_escape(k) + "</li>";
        if (list.empty()) list = "<li>—</li>";
        std::string fu;
        for (const auto& k : sm.follow_ups) fu += "<li>" + html_escape(k) + "</li>";
        if (fu.empty()) fu = "<li>—</li>";
        std::string wo;
        for (const auto& k : sm.work_orders) wo += "<li>" + html_escape(k) + "</li>";
        if (wo.empty()) wo = "<li>—</li>";
        h += "<table style=\"width:100%;border-collapse:collapse;font-size:13px;\">";
        row("意图", sm.intent.empty() ? std::string("—") : sm.intent);
        row("情绪", sm.sentiment.empty() ? std::string("—") : sm.sentiment);
        h += "</table>";
        h += "<p style=\"font-size:13px;margin:8px 0 2px;color:#64748b;\">关键信息</p><ul style=\"font-size:13px;margin:0 0 8px;\">" +
             list + "</ul>";
        h += "<p style=\"font-size:13px;margin:8px 0 2px;color:#64748b;\">后续跟进</p><ul style=\"font-size:13px;margin:0 0 8px;\">" +
             fu + "</ul>";
        h += "<p style=\"font-size:13px;margin:8px 0 2px;color:#64748b;\">工单号</p><ul style=\"font-size:13px;margin:0 0 8px;\">" +
             wo + "</ul>";
    }
    if (with_transcript) {
        h += "<h3 style=\"font-size:15px;margin:20px 0 8px;\">转写全文</h3>";
        if (!ctx.transcript || ctx.transcript->segments.empty()) {
            h += "<p style=\"font-size:13px;color:#64748b;\">（暂无转写内容）</p>";
        } else {
            h += "<div style=\"font-size:13px;line-height:1.7;\">";
            for (const auto& seg : ctx.transcript->segments) {
                const std::string text = ctx.mask ? mask_sensitive_text(seg.text) : seg.text;
                int sec = seg.t < 0 ? 0 : seg.t;
                char tbuf[16];
                std::snprintf(tbuf, sizeof(tbuf), "[%02d:%02d] ", sec / 60, sec % 60);
                h += "<p style=\"margin:4px 0;\"><b>" + html_escape(speaker_label(seg.speaker)) +
                     "</b> " + html_escape(std::string(tbuf)) + html_escape(text) + "</p>";
            }
            h += "</div>";
        }
    }
    if (!attach_note.empty()) {
        h += "<p style=\"font-size:12px;color:#b45309;margin-top:16px;\">" + html_escape(attach_note) +
             "</p>";
    }
    h += "<p style=\"font-size:12px;color:#94a3b8;margin-top:20px;\">本邮件由 CallDesk AI 自动发送，内容仅用于通话留档与跟进。</p>";
    h += "</div></body></html>";
    return h;
}

std::string new_message_id() {
    std::string id = uuid_v4();
    std::string hex;
    for (char c : id) {
        if (c != '-') hex += c;
    }
    return "<" + hex + "@calldesk.local>";
}

}  // namespace

MailConfig MailConfig::load(SettingsStore& settings) {
    MailConfig c;
    c.enabled = settings.get_bool("mail.enabled", false);
    c.to = parse_recipients(settings.get_string("mail.to", "call-records@yunqi.example.com"));
    c.from = trim_copy(settings.get_string("mail.from", "calldesk@yunqi.example.com"));
    c.smtp_host = trim_copy(settings.get_string("mail.smtp_host", "smtp.yunqi.example.com"));
    c.smtp_port = static_cast<int>(settings.get_int("mail.smtp_port", 465));
    c.smtp_tls = trim_copy(settings.get_string("mail.smtp_tls", ""));
    if (c.smtp_tls != "ssl" && c.smtp_tls != "starttls" && c.smtp_tls != "plain") {
        c.smtp_tls = c.smtp_port == 465 ? "ssl" : (c.smtp_port == 587 ? "starttls" : "plain");
    }
    c.pass_ref = settings.get_string("mail.pass_ref", "keychain://mail.smtp.pass");
    c.content = settings.get_string("mail.content", "summary");
    if (c.content != "summary" && c.content != "summary_transcript" &&
        c.content != "summary_transcript_recording") {
        c.content = "summary";
    }
    c.retry = settings.get_string("mail.retry", "2x1m");
    if (c.retry != "2x1m" && c.retry != "none") c.retry = "2x1m";
    return c;
}

std::vector<std::string> parse_recipients(const std::string& raw) {
    // 先按中文逗号/分号切分，再按英文逗号/分号切分
    std::vector<std::string> parts;
    std::string cur;
    const std::string zh_comma = "\xEF\xBC\x8C";  // ，
    const std::string zh_semi = "\xEF\xBC\x9B";   // ；
    for (size_t i = 0; i < raw.size();) {
        if (raw.compare(i, zh_comma.size(), zh_comma) == 0) {
            parts.push_back(cur);
            cur.clear();
            i += zh_comma.size();
        } else if (raw.compare(i, zh_semi.size(), zh_semi) == 0) {
            parts.push_back(cur);
            cur.clear();
            i += zh_semi.size();
        } else {
            cur += raw[i];
            ++i;
        }
    }
    parts.push_back(cur);
    std::vector<std::string> out;
    for (const auto& p : parts) {
        std::string c;
        for (char ch : p) {
            if (ch == ',' || ch == ';') {
                const std::string t = trim_copy(c);
                if (!t.empty()) out.push_back(t);
                c.clear();
            } else {
                c += ch;
            }
        }
        const std::string t = trim_copy(c);
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

bool is_valid_email(const std::string& s) {
    if (s.empty() || s.size() > 254) return false;
    const size_t at = s.find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= s.size()) return false;
    if (s.find('@', at + 1) != std::string::npos) return false;
    for (char c : s) {
        if (static_cast<unsigned char>(c) <= 0x20 || c == '\r' || c == '\n') return false;
    }
    const std::string domain = s.substr(at + 1);
    if (domain.empty() || domain.front() == '.' || domain.back() == '.' ||
        domain.find('.') == std::string::npos || domain.find("..") != std::string::npos) {
        return false;
    }
    for (char c : domain) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '.';
        if (!ok) return false;
    }
    size_t start = 0;
    while (start <= domain.size()) {
        const size_t dot = domain.find('.', start);
        const std::string label =
            domain.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        if (label.empty() || label.front() == '-' || label.back() == '-') return false;
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return true;
}

std::string MailMessage::to_header() const {
    std::string out;
    for (size_t i = 0; i < to.size(); ++i) {
        if (i) out += ", ";
        out += to[i];
    }
    return out;
}

MailMessage render_call_mail(const MailConfig& config, const MailRenderContext& ctx) {
    MailMessage m;
    m.from_address = config.from;
    m.to = config.to;
    m.date_ms = ctx.now_ms;
    m.message_id = new_message_id();
    const CallRecord& r = ctx.record;
    const std::string masked = r.number_masked.empty() ? mask_phone(r.number) : r.number_masked;
    const std::string peer_display =
        !r.contact_name.empty() ? r.contact_name : (ctx.mask ? masked : r.number);
    const CivilTime t = civil_from_ms_local(r.started_at > 0 ? r.started_at : ctx.now_ms);
    char tbuf[32];
    std::snprintf(tbuf, sizeof(tbuf), "%02d-%02d %02d:%02d", t.month, t.day, t.hour, t.minute);
    m.subject = "[CallDesk] 通话记录 · " + direction_label(r.direction) + " · " + peer_display +
                " · " + tbuf + " · " + format_duration(r.duration_sec);

    const bool with_transcript =
        config.content == "summary_transcript" || config.content == "summary_transcript_recording";
    std::string attach_note;
    if (config.content == "summary_transcript_recording") {
        if (ctx.recording_path.empty()) {
            attach_note = "（无录音文件可附加）";
        } else {
            std::error_code ec;
            const auto sz = std::filesystem::file_size(ctx.recording_path, ec);
            if (ec) {
                attach_note = "（录音文件不存在，未随邮件附上）";
            } else if (static_cast<int64_t>(sz) > config.max_attachment_bytes) {
                attach_note = "（录音文件超过 20 MB 大小上限，未随邮件附上）";
            } else {
                std::ifstream ifs(ctx.recording_path, std::ios::binary);
                std::string data((std::istreambuf_iterator<char>(ifs)),
                                 std::istreambuf_iterator<char>());
                if (data.empty() && sz > 0) {
                    attach_note = "（录音文件读取失败，未随邮件附上）";
                } else {
                    MailAttachment a;
                    a.filename = std::filesystem::path(ctx.recording_path).filename().string();
                    // 根据录音文件后缀设置 MIME 类型（WAV 或 MP3）
                    a.content_type = a.filename.size() >= 4 &&
                                             a.filename.compare(a.filename.size() - 4, 4, ".mp3") == 0
                                         ? "audio/mpeg"
                                         : "audio/wav";
                    a.data = std::move(data);
                    m.attachments.push_back(std::move(a));
                }
            }
        }
    }
    const std::string when = datetime_local(r.started_at > 0 ? r.started_at : ctx.now_ms);
    m.text_body = body_plain(ctx, peer_display, when, with_transcript, attach_note);
    m.html_body = body_html(ctx, peer_display, when, with_transcript, attach_note);
    return m;
}

MailMessage render_test_mail(const MailConfig& config, const std::string& node_name,
                             const std::string& app_version, const std::string& line_status,
                             int64_t now_ms) {
    MailMessage m;
    m.from_address = config.from;
    if (!config.to.empty()) m.to.push_back(config.to.front());
    m.date_ms = now_ms;
    m.message_id = new_message_id();
    m.subject = "[CallDesk] SMTP 测试邮件 · " + (node_name.empty() ? std::string("未命名节点") : node_name);
    const std::string when = datetime_local(now_ms);
    m.text_body = "这是一封 CallDesk AI 发送的 SMTP 测试邮件。\r\n\r\n发送时间：" + when +
                  "\r\n应用版本：" + app_version + "\r\n节点：" +
                  (node_name.empty() ? std::string("—") : node_name) + "\r\n线路状态：" +
                  (line_status.empty() ? std::string("—") : line_status) + "\r\n";
    m.html_body = "<html><body style=\"font-family:sans-serif;font-size:14px;\"><p>这是一封 <b>CallDesk AI</b> 发送的 SMTP 测试邮件。</p><ul><li>发送时间：" +
                  html_escape(when) + "</li><li>应用版本：" + html_escape(app_version) +
                  "</li><li>节点：" + html_escape(node_name.empty() ? std::string("—") : node_name) +
                  "</li><li>线路状态：" +
                  html_escape(line_status.empty() ? std::string("—") : line_status) +
                  "</li></ul></body></html>";
    return m;
}

std::string base64_encode(const std::string& data, bool wrap_lines) {
    static const char* kTable = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4 + (wrap_lines ? data.size() / 57 + 2 : 0));
    size_t col = 0;
    for (size_t i = 0; i < data.size(); i += 3) {
        const unsigned char b0 = static_cast<unsigned char>(data[i]);
        const unsigned char b1 = i + 1 < data.size() ? static_cast<unsigned char>(data[i + 1]) : 0;
        const unsigned char b2 = i + 2 < data.size() ? static_cast<unsigned char>(data[i + 2]) : 0;
        char chunk[4];
        chunk[0] = kTable[b0 >> 2];
        chunk[1] = kTable[((b0 & 0x03) << 4) | (b1 >> 4)];
        chunk[2] = i + 1 < data.size() ? kTable[((b1 & 0x0f) << 2) | (b2 >> 6)] : '=';
        chunk[3] = i + 2 < data.size() ? kTable[b2 & 0x3f] : '=';
        for (int k = 0; k < 4; ++k) {
            out += chunk[k];
            if (wrap_lines) {
                ++col;
                if (col == 76) {
                    out += "\r\n";
                    col = 0;
                }
            }
        }
    }
    if (wrap_lines && col != 0) out += "\r\n";
    return out;
}

std::string rfc5322_date(int64_t ms) {
    static const char* kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const CivilTime t = civil_from_ms_utc(ms);
    const int64_t days = ms / 86400000LL;
    int wd = static_cast<int>((days + 4) % 7);  // 1970-01-01 为周四
    if (wd < 0) wd += 7;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s, %02d %s %04d %02d:%02d:%02d +0000", kDays[wd], t.day,
                  kMonths[(t.month - 1) % 12], t.year, t.hour, t.minute, t.second);
    return buf;
}

std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string build_mime(const MailMessage& msg) {
    const std::string eol = "\r\n";
    std::string head;
    head += "From: " + msg.from_name + " <" + msg.from_address + ">" + eol;
    head += "To: " + msg.to_header() + eol;
    head += "Subject: =?UTF-8?B?" + base64_encode(msg.subject, false) + "?=" + eol;
    head += "Date: " + rfc5322_date(msg.date_ms) + eol;
    head += "Message-ID: " + msg.message_id + eol;
    head += "MIME-Version: 1.0" + eol;
    head += "X-Mailer: CallDesk AI" + eol;

    std::string uid = uuid_v4();
    std::string hex;
    for (char c : uid) {
        if (c != '-') hex += c;
    }
    const std::string alt_boundary = "cd-alt-" + hex;
    const std::string mix_boundary = "cd-mix-" + hex;

    std::string alt;
    alt += "--" + alt_boundary + eol;
    alt += "Content-Type: text/plain; charset=UTF-8" + eol;
    alt += "Content-Transfer-Encoding: base64" + eol + eol;
    alt += base64_encode(msg.text_body, true) + eol;
    alt += "--" + alt_boundary + eol;
    alt += "Content-Type: text/html; charset=UTF-8" + eol;
    alt += "Content-Transfer-Encoding: base64" + eol + eol;
    alt += base64_encode(msg.html_body, true) + eol;
    alt += "--" + alt_boundary + "--" + eol;

    if (msg.attachments.empty()) {
        head += "Content-Type: multipart/alternative; boundary=\"" + alt_boundary + "\"" + eol + eol;
        return head + alt;
    }
    std::string mix;
    mix += "--" + mix_boundary + eol;
    mix += "Content-Type: multipart/alternative; boundary=\"" + alt_boundary + "\"" + eol + eol;
    mix += alt;
    for (const auto& a : msg.attachments) {
        mix += "--" + mix_boundary + eol;
        mix += "Content-Type: " + a.content_type + "; name=\"" + a.filename + "\"" + eol;
        mix += "Content-Transfer-Encoding: base64" + eol;
        mix += "Content-Disposition: attachment; filename=\"" + a.filename + "\"" + eol + eol;
        mix += base64_encode(a.data, true) + eol;
    }
    mix += "--" + mix_boundary + "--" + eol;
    head += "Content-Type: multipart/mixed; boundary=\"" + mix_boundary + "\"" + eol + eol;
    return head + mix;
}

}  // namespace calldesk::mail
