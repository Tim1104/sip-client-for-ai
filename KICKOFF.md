# CallDesk AI — 新任务开工包（KICKOFF）

> **怎么用**：在 WorkBuddy 新建一个任务，工作目录选 `/Users/wulianghua/WorkBuddy/2026-12-25-08-57-49`，把下面「给新任务的提示词」整段复制粘贴发送即可开工。
> 本文件同时是**任务书**：新任务里的 Agent 会在读完本文件后按「首个任务 → 里程碑」推进。

---

## 给新任务的提示词（整段复制）

```text
你接手「CallDesk AI」桌面客户端（Windows / macOS / Ubuntu 的 AI 呼叫中心 SIP 客户端）的全部实现工作。当前工作目录即为项目根目录。

先按顺序读：1) KICKOFF.md（任务书）；2) AGENTS.md（项目约定）；3) aicall-ui/PRD.md（v1.3，唯一规范：范围、逐页规格与验收标准、7.3 AI 对接协议、7.4 遥测/远程管理、7.6 软件更新、Q 表；文件很长，按章节跳读）；4) calldesk/docs/decisions.md（已拍板决策与待确认项默认值）；5) aicall-ui/index.html（高保真原型，仅作视觉/文案/控件 id 参照，不是生产代码）。

现状：calldesk/ 已有 M0 部分骨架——GPLv3 许可、CLA/贡献指南/第三方声明、CMake 骨架、src/core/rules 纯 C++ 规则库与 tests/rules_test.cpp（63 条断言通过，运行 ./calldesk/tests/run_tests.sh 验证）；其余模块为带 README 的空目录。本机（macOS arm64）只有 clang++，没有 cmake / Qt 6 / PJSIP，终端可能无法访问外网。

必须遵守：客户端整体 GPL-3.0-or-later（新源文件加 SPDX 头；不得把闭源代码/二进制放进客户端进程；不得引入 GPLv3 不兼容依赖）；只有 AI 对接协议与遥测/更新协议参考 sip-ai-phone，其余产品行为按 PRD 与原型；不做 CRM 弹屏、AI 外呼、话术模板、企业/租户名称同步、服务端 Agent 策略 UI；凭证只进系统钥匙串、不落日志；原型里的 mock 数字全部清零；每个外部依赖模块带 Mock 实现。

工作方式：从本文件「首个任务」开始做，完成 M0 剩余项后按里程碑顺序推进 M1 → M7。每完成一个可验证的小步就运行测试/构建并记录结果；PRD 中标注「待确认」的 Q 项按 docs/decisions.md 的默认做法实现并在交付说明中列出假设，不要停下来等待回答（影响范围、许可、数据安全的除外）。新依赖或新工具装不上时，先完成不依赖它的部分并明确写进汇报，不要假装已构建通过。

交付：每一步按「汇报模板」汇报（完成项 / 改动文件 / 验证结果 / 假设 / 未解决项 / 下一步），并把进展追加到 .workbuddy/memory/YYYY-MM-DD.md。
```

---

## 背景（给新 Agent 的 30 秒版）

- 产品：桌面 SIP 客户端，接 PBX / 运营商线路；**呼入由 AI 接待**（Pipecat Realtime WebSocket，按需建立、挂断/转接即断开），支持人工外呼、多账号、录音、转写、转人工（含 **转联系人** `transfer_to_contact`）、邮件推送、遥测与远程配置、任务制更新、日志与抓包诊断。
- 规范：`aicall-ui/PRD.md`（v1.3，约 2050 行）——第 6 章逐页规格 + AC，第 7 章协议（7.3 AI、7.4 遥测、7.6 更新 **已按参考实现冻结**），第 8 章原型对照与 mock 清单，第 10 章里程碑，第 11 章 DoD 与测试种子，第 12 章 Q 表。
- 原型：`aicall-ui/index.html`（单文件可点击，8 个视图 + 3 个浮层，可切换 Windows/macOS/Ubuntu 外观）。
- 参考实现（只查协议，不要抄产品行为）：`~/Documents/gitee/sip-ai-phone`，模块索引见 PRD 附录 C。**注意：其 `.env.example` 含疑似真实凭证，不要打开抄录、不要并入公开仓库**。

## 现状清单

| 已有 | 说明 |
| --- | --- |
| `calldesk/LICENSE`、`COPYING.PJSIP`、`third_party/COPYING.GPL-2.0`、`docs/licenses/` | GPLv3 主许可 + PJSIP 许可说明 |
| `calldesk/CLA.md`、`CONTRIBUTING.md`、`THIRD-PARTY-NOTICES.md` | 开源合规文件（CLA 为模板，待法务启用） |
| `calldesk/CMakeLists.txt`、`cmake/FindPJSIP.cmake` | 只构建 `calldesk_core` 与测试；Qt/PJSIP 找不到时自动跳过 |
| `calldesk/src/core/rules/{config_rules,transfer_rules}.{h,cpp}` | **已实现**：AI 连接校验（地址/Agent UUID/API Key）、遥测 Relay 地址校验、兜底号码、触发条件、并发上限、转人工候选排序、`transfer_to_contact` 解析、`transfer_to_extension` 校验（PRD 6.9.2 / 6.10.6 / 7.3.8） |
| `calldesk/tests/rules_test.cpp` | 63 条断言，`./calldesk/tests/run_tests.sh` 已通过 |
| `calldesk/src/{app,ui,sip,media,ai,transcription,records,contacts,mail,telemetry,diagnostics,updater,storage}/README.md` | 各模块职责 / PRD 引用 / 里程碑 |
| `calldesk/docs/decisions.md` | D1–D10 已决 + Q36/Q38/Q41/Q42/Q44 待确认（含默认做法） |
| `.gitignore`、`calldesk/.editorconfig`、`calldesk/COPYING.PJSIP` | 忽略规则、编辑器约定、PJSIP 许可说明（已就绪） |

**尚未建立**：git 仓库（未 `git init`）、CI、`.clang-format`、Qt 6 UI、PJSIP 适配、其余任何业务模块、Mock 适配器。

**本机环境**：macOS arm64；有 `clang++`（Apple clang 16）、`git`、Homebrew（已装 `opus`、`openssl@3` 等）；**没有** `cmake`、Qt 6、PJSIP；在 Agent 终端里 `curl` 访问外网会失败（502/超时）——装依赖请给出命令让用户在终端执行，或在新任务中先探测网络。

## 首个任务（M0 剩余项，按顺序做）

1. `git init`（仓库根 = 本工作目录；根目录已有 `.gitignore`，已忽略 build、依赖、本地数据、`.workbuddy/`、`.DS_Store`），做首次提交，确认 `aicall-ui/` 原型与 PRD 一并入库。
2. 补齐 `.clang-format`（基于 LLVM，4 空格，列宽 100；`calldesk/.editorconfig` 已有）与 CI 配置（`.github/workflows/ci.yml` 或 Gitee Go）：三平台矩阵，先只跑 `tests/run_tests.sh` 与 CMake 构建 core。
3. 装依赖并验证：`brew install cmake qt`、PJSIP（建议写 `scripts/build_pjsip.sh`：下载 GPL 版 pjproject 2.14+ → `./configure --enable-shared` 或静态 → 安装到 `calldesk/third_party/pjsip`），然后 `cmake --build` 跑通 core + 测试。
4. 搭 Qt 6 客户端壳：`src/app/main.cpp`（单实例、主窗口）、`src/ui/`（侧栏 216px + 顶栏 62px + 内容区；8 个视图空壳可切换，objectName 沿用原型 id，见 PRD 附录 B；浅色主题 tokens 照 PRD 5.1：主色 `#2563EB`、AI 紫 `#6D4AFF`、圆角 14px；Toast 组件）。
5. `storage/`：SQLite 打开与迁移框架、`settings` JSON 读写、钥匙串封装接口（Keychain / DPAPI / libsecret + 文件加密回退）——先只实现 macOS Keychain 也可，接口留全。
6. 加一个「关于」页/弹窗：显示 GPLv3、`COPYING.PJSIP`、第三方声明与源码地址（PRD 3.3.5 第 1 条）。
7. 验收：`cmake --build` 成功、`ctest` 通过、客户端可启动并切换 8 个空视图、设置可持久化；汇报时给出截图/命令输出。

> 若 Qt 装不上：先完成 1–2 与 `storage/` 的纯逻辑部分（可用 SQLite 命令行/纯 C++ 接口 + Mock），并在汇报里写明阻塞点。

## 后续里程碑（详见 PRD 第 10 章；每个里程碑的 AC 见第 6 章对应小节）

| 里程碑 | 内容 | 关键退出条件 |
| --- | --- | --- |
| M0 工程骨架 | 见上「首个任务」；含三平台构建、主题 tokens、基础组件、i18n 骨架 | 三平台可启动，8 页可切换（空数据），设置可持久化 |
| M1 SIP 注册与多账号 | PJSIP 封装（`sip/`）、账号 CRUD、注册/注销/重注册、SRV/Outbound/TLS/SRTP、连接测试、注册状态 UI、诊断日志接入 | AC 6.8 的 1–5 全过；抓包（或日志）可见 REGISTER 往返 |
| M2 拨号与通话控制 | 人工外呼、来电弹屏、接听/拒接/未接、静音/保持/挂断、盲转/咨询转（REFER）、通话记录落库与列表/抽屉 | 真实 PBX 双机互通：外呼、来电、拒接、保持、转接 |
| M3 录音与转写管线 | 双声道 WAV 录音落盘、播放器、转写存储与展示、搜索高亮、摘要/信息 tab、留存清理、脱敏、内线不录音 | 录音可播放/下载；转写全文对齐时间；清理任务可验证 |
| M4 AI 按需接入 | Pipecat ws 客户端（7.3 全部时序）、会话生命周期、实时转写面板、打断、测试连接、超时/重连（≤3 次）、转人工目标与兜底、`transfer_to_contact`、自动策略、AI 页全部配置 | AC 6.2 / 6.3 / 6.9 全过；空闲连接数恒 0；挂断/转接 1 s 内关闭 |
| M5 记录/联系人/邮件 | 记录筛选/搜索/分页/导出、联系人 CRUD/导入/`aiHandover` 联动、邮件队列/模板/测试/重试 | AC 6.5 / 6.7 / 6.10.5 全过；真实 SMTP 收信 |
| M6 遥测/更新/诊断 | sip-relay 心跳/事件 outbox/manifest、更新任务全流程与回滚、日志模块/级别/滚动、抓包 pcap、诊断包、实时控制台 | AC 6.10.6–6.10.8 全过；诊断包可被 Wireshark 打开 |
| M7 打磨与发布 | 通知/托盘/热键/开机自启、外观与语言、性能、三平台签名打包、自动更新端到端、文档与用户手册 | 三平台安装包可安装并自动升级；回归清单通过；**不走 Mac App Store** |

> 依赖：M1 → M2 → M3；M2 完成后 M4 与 M5 可并行（M4 依赖通话状态机）；M6 依赖 M1/M2/M4 的数据；M7 最后。

## 硬约束（做之前先背下来）

1. **许可**：GPL-3.0-or-later；新文件 SPDX 头；发布包必须附对应源码与 pjproject 补丁；EULA 不得加再分发/修改限制；更新器不得硬阻断用户自替换二进制（PRD 3.3.5）；外部贡献需 CLA；不引入闭源二进制/专有驱动（Npcap）；不引入 GPLv3 不兼容依赖。
2. **范围**：不做 CRM 弹屏、AI 外呼、话术模板、企业/租户名称同步；参考实现的服务端 Agent 策略（营业时间、叫醒、动态分机白黑名单、failover、最大时长、RTP 超时、忙时重定向、`transfer_method=api`）不进客户端 UI/行为；manifest 下发这些键仅保存。
3. **协议不猜**：AI 见 7.3，遥测见 7.4，更新见 7.6（已按 `sip-ai-phone` 冻结）；其余协议（SMTP 模板、诊断包、本地设置键）按 PRD 默认实现并标明假设。
4. **凭证**：SIP 密码 `#accPass`、AI `#aiEndpoint/#aiAgentId/#aiKey`、遥测 `#teleToken`、SMTP `#mailPass`，只进系统钥匙串，不落盘、不进日志/诊断包；生产态不回显明文。
5. **原型只作参照**：不要照抄 JS；mock 数字/假计时（8 s 对话脚本、1.6 s 假转接、1.2 s 假测试、700 ms 假上报等，PRD 8.2）全部替换为真实实现或空态。
6. **每模块带 Mock**：AI / SMTP / 遥测 / 更新 / SIP 适配器都有 Mock，保证无外部环境可跑全流程与自动化测试。
7. **写操作即持久化**；错误路径必须有 Toast + 日志；CSV 导入防公式注入；SQL 参数化。

## 常见坑（前人踩过）

- 原型里 `#btnAiTest`、`#btnAiToggle` 绑定过 `endCall` 参数误传、全局开关重复切换——实现时统一走「一次点击一个动作」，事件用 `() => fn()`。
- 无头浏览器/测试里 CSS transition 不结束导致读数不准——测试时禁用动画。
- 「人工接管 + AI 继续转写」与「转人工」是两条路径：只有 `transfer_to_human` / `transfer_to_contact` 才 REFER 移出并关闭 ws（Q35）。
- 遥测 401/403 **不停止**重试（PRD 7.4.1）；不是 `X-Node-Token` 而是 `Authorization: Bearer`；不是完整路径而是基础地址。
- `room_number` 仅 3–6 位纯数字分机来电才传给 AI；外线不传。
- `transfer_to_contact` 未命中/歧义/未开启统一回 `Contact not available for AI transfer: <x>`，不要向 AI 泄露"该人存在但未开启"。
- 本机终端 `curl` 可能无外网：装依赖让用户执行或先探测，不要反复重试同一命令。
- 不要打开或抄录 `~/Documents/gitee/sip-ai-phone/.env.example`（含疑似真实凭证）。

## 需要用户/平台侧配合的事项（Agent 遇到时列出，不要卡住）

| 事项 | 说明 |
| --- | --- |
| 环境安装 | `cmake`、Qt 6、PJSIP 2.14+（GPL 版）需在用户终端安装或编译；Apple Silicon 上注意 Qt 架构一致 |
| 平台确认 Q36 / Q38 / Q41 / Q42 / Q44 | 见 `calldesk/docs/decisions.md` 末表（ws 重连上下文、音色透传、遥测脱敏、更新包类型、转联系人枚举） |
| CLA 法务审核与生效 | `calldesk/CLA.md` 为模板 |
| 真实 PBX / 运营商线路 / SMTP / AI 平台联调环境 | M2、M4、M5 的真实联调需要；没有时用 Mock 与本地回环 |

## 汇报模板（每一步）

```
完成：<做了什么，对应 PRD 小节 / 里程碑>
改动：<文件列表，新建/修改>
验证：<命令 + 结果，如 ./calldesk/tests/run_tests.sh → ALL PASS: 63/63；或构建/截图>
假设：<对 PRD 未明示项的处理>
未解决 / 阻塞：<缺依赖、需用户操作、待确认 Q>
下一步：<建议的下一小步>
```
