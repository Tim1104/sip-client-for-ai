# 贡献指南

## 开工前

- 读 `../KICKOFF.md`、`../aicall-ui/PRD.md`（至少你的模块对应章节 + 7.3/7.4/7.6 中相关协议）、`docs/decisions.md`。
- 外部贡献者需要先签 `CLA.md`（见文内签署方式）。
- 运行 `./tests/run_tests.sh` 确认基线通过。

## 提交规则

1. **许可头**：新增源文件首行 `// SPDX-License-Identifier: GPL-3.0-or-later`（脚本/CMake 用 `#` 注释）；不要删除 `LICENSE`、`COPYING.PJSIP`。
2. **代码风格**：C++17；4 空格缩进；文件名 `snake_case`；类型 `PascalCase`；函数/变量 `snake_case`；见 `.clang-format`（M1 引入）与 `.editorconfig`。
3. **分层**：业务层与 UI 不得直接依赖 PJSIP / Qt 网络类型以外的栈类型；协议与外部依赖收口到 `sip/ media/ ai/ telemetry/ mail/ updater/` 适配模块，并提供 Mock（PRD 11.1 第 4 条）。
4. **不猜协议**：AI 消息格式/时序见 PRD 7.3，遥测见 7.4，更新见 7.6；未覆盖项按 `docs/decisions.md` 的默认做法实现并写明假设。
5. **凭证安全**：不得提交任何真实凭证、令牌、密码、`.env`；`sip-ai-phone` 仅作协议参考，不要并入本仓库。示例值用占位符。
6. **测试**：新增/修改规则或协议解析必须带单测；`./tests/run_tests.sh` 必须通过。
7. **提交信息**：`<模块>: <一句话>`，例如 `ai: 按 7.3.4 实现 client-ready → bot-ready 握手`；一个提交一件事。
8. **UI 命名**：QML objectName / Widgets objectName 沿用原型 DOM id（PRD 附录 B），便于对照验收。
9. **原型数字清零**：不留 `128 / 64% / 1,284 / 6.8GB / v14 / 今天 09:57:20 / 86 封` 等 mock（PRD 11.1 第 6 条）。
10. **不做清单**：CRM 弹屏、AI 外呼、话术模板、企业名同步、服务端 Agent 策略 UI（PRD 2.2、2.1.1）。

## 许可合规自检（PR 模板见 M1）

- [ ] 新文件 SPDX 头已加
- [ ] 未新增不兼容许可的依赖（必要时更新 `THIRD-PARTY-NOTICES.md` 与 SBOM）
- [ ] 未把闭源代码/二进制放进客户端进程
- [ ] 未提交凭证/真实手机号/录音样本
- [ ] `./tests/run_tests.sh` 通过
