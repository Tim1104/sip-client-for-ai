# AGENTS.md — CallDesk AI 项目约定（给 AI 协作者）

## 先读（按顺序）

1. `KICKOFF.md` — 新任务提示词 + 任务书 + 首个任务 + 汇报模板
2. `aicall-ui/PRD.md` — v1.3 唯一规范（按章节跳读：范围 2、技术栈与许可 3、状态机 4–5、逐页规格 6、协议 7.3/7.4/7.6、原型对照 8、里程碑 10、DoD 11、Q 表 12）
3. `calldesk/docs/decisions.md` — 已拍板决策 D1–D10 与待确认项默认做法
4. `aicall-ui/index.html` — 高保真原型（视觉/文案/控件 id 参照，**不是生产代码**）

## 硬约束

- **许可**：客户端整体 `GPL-3.0-or-later`。新源文件首行加 `// SPDX-License-Identifier: GPL-3.0-or-later`；不删 `calldesk/LICENSE`、`COPYING.PJSIP`；不同进程混入闭源二进制；不引入 GPLv3 不兼容依赖；新增依赖更新 `calldesk/THIRD-PARTY-NOTICES.md`。
- **范围**：不做 CRM 弹屏、AI 外呼、话术模板、企业/租户名称同步、参考实现的服务端 Agent 策略 UI（PRD 2.2、2.1.1）。
- **协议**：AI 对接按 PRD 7.3、遥测按 7.4、更新按 7.6（已按 `sip-ai-phone` 冻结）；不要自创消息格式；其他按 PRD 默认值实现并记录假设。
- **凭证**：只存系统钥匙串；不落明文、不进日志/诊断包、不进仓库；不要打开或抄录 `~/Documents/gitee/sip-ai-phone/.env.example`（含疑似真实凭证）。
- **原型**：mock 数字与假计时全部替换（PRD 8.2 / 8.3）；控件命名沿用原型 id（PRD 附录 B）。
- **架构**：`sip/`、`media/`、`ai/`、`telemetry/`、`mail/`、`updater/` 为适配层，业务与 UI 不直接引用外部栈类型；每个适配层带 Mock。
- **测试**：先跑 `./calldesk/tests/run_tests.sh`（当前基线 63 断言全过）；规则/协议/状态机改动必须带单测。
- **环境**：本机只有 `clang++`；`cmake`、Qt 6、PJSIP 未安装；终端可能无外网——装依赖给出命令让用户执行，不要反复重试同一失败命令。

## 目录

- `aicall-ui/` — PRD 与原型（文档）
- `calldesk/` — 代码仓库（M0 骨架 + `src/core/rules` 已实现）
- `.workbuddy/memory/YYYY-MM-DD.md` — 每日进展日志（追加，不覆盖）

## 交付

每步按 `KICKOFF.md` 的「汇报模板」输出：完成 / 改动 / 验证 / 假设 / 阻塞 / 下一步，并追加到当日 memory 日志。
