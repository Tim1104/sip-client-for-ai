# src/telemetry — 遥测与远程管理

sip-relay 协议：心跳（默认 30s）、事件 outbox（call.record / deployment.state，默认 60s）、manifest（19+3 键整份原子应用）、更新任务轮询、instance_id、失败退避与抖动；不含企业/租户名。

- 规范：PRD 6.10.6、7.4、Q37
- 里程碑：M6
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）
