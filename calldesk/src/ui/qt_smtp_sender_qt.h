// SPDX-License-Identifier: GPL-3.0-or-later
// 真实 SMTP 传输（PRD 6.10.5）：QSslSocket + AUTH PLAIN/LOGIN；465 隐式 TLS / 587 STARTTLS / 25 明文；
// 证书校验始终开启（VerifyPeer）。SMTP 会话在工作线程中阻塞执行，调用线程以局部事件循环等待结果，
// 界面保持响应；MailService 的 processing_ 标志阻止发送期间的重入。
#pragma once

#include "mail/mail_service.h"

namespace calldesk {

class QtSmtpSender : public mail::IMailSender {
public:
    QtSmtpSender() = default;
    ~QtSmtpSender() override = default;

    void attach(SettingsStore& settings, Keychain& keychain) override;
    mail::MailSendResult send(const mail::MailMessage& msg) override;

private:
    SettingsStore* settings_ = nullptr;
    Keychain* keychain_ = nullptr;
};

}  // namespace calldesk
