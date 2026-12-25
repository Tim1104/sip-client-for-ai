# CallDesk AI — 开源 AI 呼叫中心桌面客户端

> 面向 AI 呼叫中心的跨平台（Windows / macOS / Ubuntu）SIP 客户端：SIP 走 PBX / 运营商线路，AI 走 Pipecat Realtime WebSocket（按需连接、用完即断），支持多账号、录音、转写、转人工（含转联系人）、遥测与远程配置。
>
> **许可：GPL-3.0-or-later**（见 `LICENSE`）。平台侧（AI 服务、遥测/更新网关、管理后台）为独立闭源服务，仅通过 WebSocket / HTTPS 与客户端交互。

## 规范与开工材料（都在仓库上一级）

| 文件 | 作用 |
| --- | --- |
| `../KICKOFF.md` | 新任务开工提示词 + 任务书（先读） |
| `../aicall-ui/PRD.md`（v1.3） | 唯一产品/协议规范：范围、状态机、逐页规格与 AC、7.3 AI 协议、7.4 遥测、7.6 更新、7.8 数据模型、Q 表 |
| `../aicall-ui/index.html` | 高保真可点击原型（视觉、文案、DOM id 的参照，不是生产 UI） |
| `docs/decisions.md` | 已拍板决策日志（GPLv3、范围原则、凭证位置、转联系人…） |
| `../AGENTS.md` | 给 AI 协作者的项目约定 |

## 当前状态（M0 进行中）

- ✅ **M0 部分完成**：工程目录、GPLv3 许可与合规文件、CMake 骨架、`src/core/rules/` 纯 C++ 规则库（AI 连接校验、遥测地址、兜底号码/触发条件/并发、转人工候选、`transfer_to_contact` 解析、`transfer_to_extension` 校验），**63 条断言全部通过**。
- ⬜ **未开始**：Qt 6 UI（M0 剩余项 + M1）、PJSIP 适配、其余模块均为带 README 的空目录。
- 本机（macOS arm64）当前只有 `clang++`：没有 `cmake`、Qt 6、PJSIP（需由用户侧安装或新任务内先装）。

## 构建与测试

```sh
# 方式一：零依赖单测（只需要 clang++ / g++，已在本机验证通过）
./tests/run_tests.sh

# 方式二：CMake（有 cmake 时；无 Qt/PJSIP 也能构建 core 与测试）
cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure
```

## 目录

```
calldesk/
  LICENSE / COPYING.PJSIP / CLA.md / CONTRIBUTING.md / THIRD-PARTY-NOTICES.md
  CMakeLists.txt / cmake/FindPJSIP.cmake
  src/core/rules/     # 已实现：校验与转接解析（纯 C++17，无 Qt）
  src/{app,ui,core,sip,media,ai,transcription,records,contacts,mail,telemetry,diagnostics,updater,storage}/  # 见各自 README.md
  tests/rules_test.cpp  # 规则单测（M0）
  docs/               # 决策日志、许可证全文
```

## 开源合规要点（全部义务见 PRD 3.3.5）

1. 新源文件加 `// SPDX-License-Identifier: GPL-3.0-or-later`；不要删 `LICENSE` / `COPYING.PJSIP`。
2. 发布安装包必须同时提供对应源码（含构建脚本与对 pjproject 的补丁）。
3. EULA 不得附加再分发/修改/反向工程限制；商标单独声明。
4. 同一进程不得混入闭源代码（平台侧只走协议通信）。
5. 更新器不得硬阻断用户自行替换的二进制（GPLv3 §6）。
6. macOS 不走 Mac App Store（公证 DMG + Homebrew）。
7. 外部贡献必须先签 `CLA.md`；CI 需产出 SBOM 与许可扫描（M1 加入）。
8. 凭证（SIP 密码、AI API Key、节点令牌、SMTP 授权码）只存系统钥匙串，不落日志、不进仓库。
