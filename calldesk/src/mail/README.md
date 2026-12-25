# src/mail — 邮件推送

SMTP（465/587/25，SSL/STARTTLS）发送队列、模板、失败重试、测试发送；挂断/转接后自动发送。

- 规范：PRD 6.10.5、7.5
- 里程碑：M5
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）

## 已实现（M5 测试通过）
- `mail_message.{h,cpp}`：`MailConfig`（读取 `mail.*` 设置键，非法值归一）、收件人解析（中英文逗号/分号）、
  三种内容档模板（摘要 / 摘要+转写全文（展示层脱敏）/ 摘要+转写+录音附件（>20 MB 或缺失时注明不附加））、
  测试邮件模板、MIME 组装（UTF-8/base64、Message-ID、RFC 5322 Date、HTML+纯文本、附件）。
- `mail_service.{h,cpp}`：`mail_queue` 持久化队列：摘要未就绪 → waiting（60 s 超时发无摘要版）；
  失败按 `2x1m` 重试 2 次（间隔 1 分钟）后终态 failed；`IMailSender`/`MockMailSender`（测试注入失败）；
  测试邮件、今日已发送统计、上次发送状态、结束 Toast 后缀。
- `smtp_protocol.{h,cpp}`：纯逻辑协议辅助——地址提取（拒 CR/LF 与不配对尖括号）、`MAIL FROM/RCPT TO` 信封、
  `smtp_data_block`（CRLF 规范化 + 行首 `.` 双写 + `\r\n.\r\n` 结束）、AUTH PLAIN/LOGIN 编码、多行应答解析、
  RCPT 接受判定、错误分类（`auth/network/rejected/smtp` 与中文文案）与 IO 错误分类（`timeout/tls/network`）。
- 真实 SMTP 传输（Qt 构建）：`src/ui/qt_smtp_sender_qt.{h,cpp}` 的 `QtSmtpSender : IMailSender`——
  QSslSocket 证书校验（`VerifyPeer` + TLS 1.2+）；465 隐式 TLS、587 STARTTLS（EHLO → STARTTLS → 升级后重新 EHLO）、
  25 明文；AUTH PLAIN 优先，服务端返回 500/501/504 时回退 LOGIN；RCPT 至少一个接受；DATA 发送 MIME；
  发送在工作线程阻塞执行，调用线程用局部 `QEventLoop` 轮询（总超时 65 s）；`MailService::processing_` 防重入。
  `CALLDESK_OFFLINE=1` 或未链接 Qt Network 时仍用离线桩。
- 自检：`CALLDESK_SMTP_SELFTEST=host:port:plain|starttls|ssl`（口令由 `CALLDESK_SMTP_PASS` 写入钥匙串）打印
  `SMTP_SELFTEST ok=… code=… text=…`。本地模拟服务器实测：明文 + AUTH PLAIN 发送完整 MIME 成功；
  错口令 535 → `code=auth`；自签证书 STARTTLS/SSL → `code=tls`（证书校验生效）；连接拒绝 → `code=network`。
  AUTH LOGIN 回退路径已实现，真实公网 SMTP（授权码）待用户环境验证。
