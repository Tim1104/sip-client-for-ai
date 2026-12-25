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
- **未完成**：真实 SMTP 传输（SSL 465 / STARTTLS 587 / 25，AUTH LOGIN/PLAIN，证书校验）——本机无 OpenSSL/Qt Network，
  仅提供 `IMailSender` 接口与 Mock；接入时实现 `SmtpSender` 即可，队列/模板/重试无需改动。
