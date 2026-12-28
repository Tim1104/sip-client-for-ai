// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/qt_smtp_sender_qt.h"

#include <QAbstractSocket>
#include <QCoreApplication>
#include <QByteArray>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QSslSocket>
#include <QString>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "mail/mail_message.h"
#include "mail/smtp_protocol.h"
#include "storage/keychain.h"
#include "storage/settings.h"

namespace calldesk {
namespace {

constexpr int kConnectTimeoutMs = 12000;
constexpr int kIoTimeoutMs = 15000;
constexpr int kOverallTimeoutMs = 60000;

struct Endpoint {
    std::string from;
    std::string host;
    int port = 465;
    std::string tls = "ssl";  // ssl | starttls | plain
    std::string user;
    std::string pass;
};

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string text_of(const QString& s) { return s.toStdString(); }

struct Reply {
    int code = 0;
    std::string text;
};

// 一次阻塞式 SMTP 会话（在独立线程中运行，不访问共享可变状态）
class SmtpSession {
public:
    explicit SmtpSession(Endpoint ep) : ep_(std::move(ep)) {}

    mail::MailSendResult run(const mail::MailMessage& msg) {
        sock_.setPeerVerifyMode(QSslSocket::VerifyPeer);
        sock_.setPeerVerifyDepth(4);
        sock_.setProtocol(QSsl::TlsV1_2OrLater);
        const QString host = QString::fromStdString(ep_.host);
        const quint16 port = static_cast<quint16>(ep_.port);

        if (ep_.tls == "ssl") {
            sock_.connectToHostEncrypted(host, port);
            if (!sock_.waitForEncrypted(kConnectTimeoutMs)) return transport_failure("connect");
        } else {
            sock_.connectToHost(host, port);
            if (!sock_.waitForConnected(kConnectTimeoutMs)) return transport_failure("connect");
        }

        mail::MailSendResult fail;
        Reply r;
        if (!read_reply(r, "greeting", &fail)) return fail;
        if (r.code != 220) return mail::smtp_error_result(r.code, r.text, "greeting");

        std::string caps;
        if (!ehlo(&caps, &fail)) return fail;

        if (ep_.tls == "starttls") {
            if (!command("STARTTLS\r\n", r, "starttls", &fail)) return fail;
            if (r.code != 220) return mail::smtp_error_result(r.code, r.text, "starttls");
            sock_.startClientEncryption();
            if (!sock_.waitForEncrypted(kIoTimeoutMs)) return transport_failure("starttls");
            if (!ehlo(&caps, &fail)) return fail;
        }

        // AUTH：配置了授权码且服务器声明 AUTH 时执行；PLAIN 优先，失败/不支持则回退 LOGIN
        if (!ep_.pass.empty()) {
            const std::string lower_caps = lower_ascii(caps);
            if (lower_caps.find("auth") != std::string::npos) {
                bool ok = false;
                const bool has_plain = lower_caps.find("plain") != std::string::npos;
                const bool has_login = lower_caps.find("login") != std::string::npos;
                if (has_plain || !has_login) {
                    if (auth_plain(&r, &fail)) {
                        ok = true;
                    } else if (fail.ok == false && fail.error_code != "auth_unsupported") {
                        return fail;
                    }
                    fail = mail::MailSendResult{};
                }
                if (!ok) {
                    if (!has_login && !has_plain) {
                        // 服务器声明 AUTH 但未列出机制：仍尝试 LOGIN
                    }
                    if (auth_login(&r, &fail)) {
                        ok = true;
                    } else {
                        return fail;
                    }
                }
            }
        }

        const std::string from_addr = mail::smtp_extract_address(msg.from_address);
        if (from_addr.empty()) return mail::smtp_io_error("rejected", QCoreApplication::translate("calldesk", "发件邮箱格式不正确").toStdString(), "mail");
        std::string env;
        env += "MAIL FROM:<" + from_addr + ">\r\n";
        std::vector<std::string> rcpts;
        for (const auto& t : msg.to) {
            const std::string a = mail::smtp_extract_address(t);
            if (!a.empty()) rcpts.push_back(a);
        }
        if (rcpts.empty()) return mail::smtp_io_error("rejected", QCoreApplication::translate("calldesk", "收件邮箱格式不正确").toStdString(), "rcpt");

        if (!command(env, r, "mail", &fail)) return fail;
        if (r.code != 250) return mail::smtp_error_result(r.code, r.text, "mail");

        int accepted = 0;
        Reply last_reject;
        for (const auto& a : rcpts) {
            if (!command("RCPT TO:<" + a + ">\r\n", r, "rcpt", &fail)) return fail;
            if (mail::smtp_rcpt_accepted(r.code)) {
                ++accepted;
            } else {
                last_reject = r;
            }
        }
        if (accepted == 0) {
            return mail::smtp_error_result(last_reject.code, last_reject.text, "rcpt");
        }

        if (!command("DATA\r\n", r, "data", &fail)) return fail;
        if (r.code != 354) return mail::smtp_error_result(r.code, r.text, "data");

        const std::string mime = mail::build_mime(msg);
        const std::string block = mail::smtp_data_block(mime);
        if (!write_all(QByteArray::fromStdString(block))) return transport_failure("data");
        if (!read_reply(r, "data", &fail)) return fail;
        if (r.code != 250) return mail::smtp_error_result(r.code, r.text, "data");

        // QUIT 尽力而为，不影响已成功的结果
        Reply quit;
        mail::MailSendResult ignored;
        if (command("QUIT\r\n", quit, "quit", &ignored)) {
            // 忽略
        }
        sock_.disconnectFromHost();
        mail::MailSendResult ok;
        ok.ok = true;
        return ok;
    }

private:
    bool ehlo(std::string* caps, mail::MailSendResult* fail) {
        Reply r;
        const std::string domain = domain_of(ep_.from);
        if (!command("EHLO " + domain + "\r\n", r, "ehlo", fail)) return false;
        if (r.code == 250) {
            *caps = r.text;
            return true;
        }
        if (r.code == 500 || r.code == 502 || r.code == 501) {
            if (!command("HELO " + domain + "\r\n", r, "helo", fail)) return false;
            if (r.code == 250) {
                caps->clear();
                return true;
            }
        }
        *fail = mail::smtp_error_result(r.code, r.text, "ehlo");
        return false;
    }

    // AUTH PLAIN：优先初始应答；服务器回 334 时再补发一次；501/504 视为不支持并交由 LOGIN 回退
    bool auth_plain(Reply* r, mail::MailSendResult* fail) {
        const std::string payload = mail::smtp_auth_plain(ep_.user, ep_.pass);
        if (!command("AUTH PLAIN " + payload + "\r\n", *r, "auth", fail)) return false;
        if (r->code == 334) {
            if (!command(payload + "\r\n", *r, "auth", fail)) return false;
        }
        if (r->code == 235) return true;
        if (r->code == 501 || r->code == 504 || r->code == 500) {
            *fail = mail::MailSendResult{false, "auth_unsupported", QCoreApplication::translate("calldesk", "服务器不支持 AUTH PLAIN").toStdString()};
            return false;
        }
        *fail = mail::smtp_error_result(r->code, r->text, "auth");
        return false;
    }

    bool auth_login(Reply* r, mail::MailSendResult* fail) {
        if (!command("AUTH LOGIN\r\n", *r, "auth", fail)) return false;
        if (r->code != 334) {
            *fail = mail::smtp_error_result(r->code, r->text, "auth");
            return false;
        }
        if (!command(mail::smtp_auth_login_user(ep_.user) + "\r\n", *r, "auth", fail)) return false;
        if (r->code != 334) {
            *fail = mail::smtp_error_result(r->code, r->text, "auth");
            return false;
        }
        if (!command(mail::smtp_auth_login_pass(ep_.pass) + "\r\n", *r, "auth", fail)) return false;
        if (r->code != 235) {
            *fail = mail::smtp_error_result(r->code, r->text, "auth");
            return false;
        }
        return true;
    }

    static std::string domain_of(const std::string& addr) {
        const size_t at = addr.rfind('@');
        if (at != std::string::npos && at + 1 < addr.size()) return addr.substr(at + 1);
        return "localhost";
    }

    mail::MailSendResult transport_failure(const std::string& stage) {
        const QAbstractSocket::SocketError e = sock_.error();
        const std::string detail = text_of(sock_.errorString());
        // 隐式 TLS/STARTTLS 阶段对端直接断开，多为证书不被信任或服务器不支持加密：归为 TLS 失败
        const bool tls_stage = ep_.tls != "plain" && (stage == "connect" || stage == "starttls");
        const bool tls_problem =
            e == QAbstractSocket::SslHandshakeFailedError || !sock_.sslHandshakeErrors().isEmpty() ||
            (tls_stage && e == QAbstractSocket::RemoteHostClosedError) ||
            (ep_.tls != "plain" && detail.find("SSL") != std::string::npos);
        if (tls_problem) return mail::smtp_io_error("tls", detail, stage);
        if (e == QAbstractSocket::SocketTimeoutError) {
            return mail::smtp_io_error("timeout", detail, stage);
        }
        return mail::smtp_io_error("network", detail, stage);
    }

    bool write_all(const QByteArray& data) {
        if (sock_.state() != QAbstractSocket::ConnectedState) return false;
        const qint64 n = sock_.write(data);
        if (n != data.size()) return false;
        sock_.flush();
        QElapsedTimer t;
        t.start();
        while (sock_.bytesToWrite() > 0 && t.elapsed() < kIoTimeoutMs) {
            if (sock_.waitForBytesWritten(200)) {
                if (sock_.bytesToWrite() == 0) break;
                continue;
            }
            if (sock_.bytesToWrite() == 0) break;
            if (sock_.state() != QAbstractSocket::ConnectedState) return false;
            if (sock_.error() == QAbstractSocket::SocketTimeoutError && t.elapsed() >= kIoTimeoutMs) {
                return false;
            }
        }
        return sock_.bytesToWrite() == 0;
    }

    bool read_reply(Reply& out, const std::string& stage, mail::MailSendResult* fail) {
        out = Reply{};
        QElapsedTimer t;
        t.start();
        while (true) {
            while (sock_.canReadLine()) {
                const QByteArray line = sock_.readLine(8192);
                if (line.isEmpty()) break;
                const mail::SmtpReplyLine pl = mail::smtp_parse_reply_line(line.toStdString());
                if (!pl.has_code) {
                    if (!pl.text.empty()) {
                        if (!out.text.empty()) out.text += " ";
                        out.text += pl.text;
                    }
                    continue;
                }
                if (out.code == 0) out.code = pl.code;
                if (!pl.text.empty()) {
                    if (!out.text.empty()) out.text += " ";
                    out.text += pl.text;
                }
                if (!pl.more) return true;
            }
            if (sock_.state() != QAbstractSocket::ConnectedState) {
                *fail = mail::smtp_io_error("network", QCoreApplication::translate("calldesk", "服务器已断开连接").toStdString(), stage);
                return false;
            }
            const int remaining = kIoTimeoutMs - static_cast<int>(t.elapsed());
            if (remaining <= 0) {
                *fail = mail::smtp_io_error("timeout", "", stage);
                return false;
            }
            if (!sock_.waitForReadyRead(std::min(remaining, 500))) {
                if (sock_.canReadLine() || sock_.bytesAvailable() > 0) continue;
                if (sock_.state() != QAbstractSocket::ConnectedState) {
                    *fail = mail::smtp_io_error("network", QCoreApplication::translate("calldesk", "服务器已断开连接").toStdString(), stage);
                    return false;
                }
                if (t.elapsed() >= kIoTimeoutMs) {
                    *fail = mail::smtp_io_error("timeout", "", stage);
                    return false;
                }
                if (sock_.error() != QAbstractSocket::SocketTimeoutError &&
                    sock_.error() != QAbstractSocket::UnknownSocketError) {
                    *fail = mail::smtp_io_error("network", text_of(sock_.errorString()), stage);
                    return false;
                }
            }
        }
    }

    bool command(const std::string& line, Reply& r, const std::string& stage,
                 mail::MailSendResult* fail) {
        if (!write_all(QByteArray::fromStdString(line))) {
            const QAbstractSocket::SocketError e = sock_.error();
            *fail = mail::smtp_io_error(e == QAbstractSocket::SocketTimeoutError ? "timeout" : "network",
                                        text_of(sock_.errorString()), stage);
            return false;
        }
        return read_reply(r, stage, fail);
    }

    Endpoint ep_;
    QSslSocket sock_;
};

}  // namespace

void QtSmtpSender::attach(SettingsStore& settings, Keychain& keychain) {
    settings_ = &settings;
    keychain_ = &keychain;
}

mail::MailSendResult QtSmtpSender::send(const mail::MailMessage& msg) {
    if (!settings_ || !keychain_) {
        return {false, "config", QCoreApplication::translate("calldesk", "SMTP 配置未初始化").toStdString()};
    }
    const mail::MailConfig cfg = mail::MailConfig::load(*settings_);
    if (cfg.smtp_host.empty()) {
        return {false, "config", QCoreApplication::translate("calldesk", "未配置 SMTP 服务器").toStdString()};
    }
    if (cfg.smtp_port <= 0 || cfg.smtp_port > 65535) {
        return {false, "config", QCoreApplication::translate("calldesk", "SMTP 端口无效").toStdString()};
    }
    Endpoint ep;
    ep.host = cfg.smtp_host;
    ep.port = cfg.smtp_port;
    ep.tls = cfg.smtp_tls;
    ep.from = mail::smtp_extract_address(msg.from_address);
    if (ep.from.empty()) ep.from = mail::smtp_extract_address(cfg.from);
    ep.user = ep.from;
    keychain_->get(keychain_key_from_ref(cfg.pass_ref), ep.pass);

    struct State {
        std::atomic<bool> done{false};
        mail::MailSendResult result;
    };
    auto st = std::make_shared<State>();
    std::thread worker([st, ep, msg]() {
        SmtpSession session(ep);
        st->result = session.run(msg);
        st->done.store(true, std::memory_order_release);
    });

    // 调用线程用局部事件循环等待工作线程完成：界面继续处理绘制/事件，不冻结
    QEventLoop loop;
    QTimer poll;
    QTimer deadline;
    poll.setInterval(20);
    deadline.setSingleShot(true);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&]() {
        if (st->done.load(std::memory_order_acquire)) loop.quit();
    });
    QObject::connect(&deadline, &QTimer::timeout, &loop, [&]() { loop.quit(); });
    if (!st->done.load(std::memory_order_acquire)) {
        poll.start();
        deadline.start(kOverallTimeoutMs + 5000);
        loop.exec();
        poll.stop();
        deadline.stop();
    }
    if (st->done.load(std::memory_order_acquire)) {
        worker.join();
        return st->result;
    }
    // 极少数情况下服务器挂起超过总超时：不再等待工作线程（其自行结束并释放）
    worker.detach();
    return mail::smtp_io_error("timeout", QCoreApplication::translate("calldesk", "发送超时").toStdString(), "session");
}

}  // namespace calldesk
