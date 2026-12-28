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

## 当前状态

- ✅ **全部模块已实现**：core 规则、SIP（PJSIP 2.14 真实引擎 + Mock）、媒体桥与双声道录音、AI（Pipecat WS + RTVI）、实时转写与 TXT/SRT 导出、邮件（真实 SMTP SSL/STARTTLS）、遥测（HTTPS）、诊断包（PRD 7.7.3）与 SIP 抓包、更新器、开机自启（macOS LaunchAgent）、系统托盘、Qt 6 桌面 UI（8 视图 + 3 浮层）、**界面国际化（zh-CN 完整 + en 全量，`.ts`/`.qm`）**。
- 离线单测 **124 组 3905 断言**全部通过（规则 63 断言 + 纯逻辑 124 组）。
- 真实环境已验证：SIP PBX 注册/呼出（200 OK）、SMTP 465/587 发送、声卡枚举回环、AI WebSocket 接听（ai_active=1）。
- 暂缓（按决策）：全局热键、AI 摘要/洞察的协议扩展、崩溃上报（minidump）。

## 构建与测试

### 1. 零依赖单测（仅需 clang++ / g++，无需 CMake、Qt、PJSIP）

```sh
./tests/run_tests.sh        # 规则单测：63 条断言
./tests/run_all_tests.sh    # 全量纯逻辑单测：124 组 3905 断言（约 20 s；不含 *_qt.cpp 与 pjsip_*.cpp）
```

### 2. CMake 完整构建（含 Qt UI 与 PJSIP 真实引擎）

依赖：CMake ≥ 3.16、Qt 6.8（需 qtwebsockets、qtmultimedia 模块）、PJSIP 2.14 静态库（`./scripts/build_pjsip.sh 2.14.1` 安装到 `third_party/pjsip`，已启用 OpenSSL 3）。无 Qt 时 CMake 只构建 core 与单测；无 PJSIP 时 `CALLDESK_WITH_PJSIP=OFF` 仍可构建（SIP 用 Mock）。

```sh
cmake -S . -B build-qt -DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.3/macos \
      -DCALLDESK_BUILD_TESTS=ON -DCALLDESK_WITH_PJSIP=ON
cmake --build build-qt --target calldesk calldesk_unit_tests calldesk_rules_test -j 8

./build-qt/calldesk_rules_test          # 规则单测：63 断言
./build-qt/calldesk_unit_tests          # 全量单测（含 Qt 相关）：113 组 3837 断言
ctest --test-dir build-qt --output-on-failure
```

> 本机当前工具链装在临时目录（`/tmp/tools` 的 cmake、`/tmp/qt/6.8.3/macos` 的 Qt），重启后可能被清理，可按需用 `python3 -m pip install --target /tmp/tools cmake ninja aqtinstall` 与 `aqt install-qt mac desktop 6.8.3 clang_64 --modules qtwebsockets qtmultimedia` 重装。

### 3. 运行

```sh
# 正常 GUI 启动（默认真实传输：遥测 HTTPS / AI WebSocket / SMTP / 真实 SIP；数据目录见 CALLDESK_DATA_DIR）
./build-qt/calldesk.app/Contents/MacOS/calldesk

# 离线/离屏冒烟（自动截 16 张界面图后退出，返回码 0）
QT_QPA_PLATFORM=offscreen CALLDESK_DATA_DIR=/tmp/calldesk-data \
  CALLDESK_OFFLINE=1 CALLDESK_FORCE_MOCK_SIP=1 CALLDESK_SHOT_DIR=/tmp/calldesk-shots \
  ./build-qt/calldesk.app/Contents/MacOS/calldesk
```

常用环境变量：`CALLDESK_OFFLINE=1`（遥测/AI/邮件回退离线桩）、`CALLDESK_FORCE_MOCK_SIP=1`（强制 Mock SIP）、`CALLDESK_DATA_DIR=<目录>`（数据目录）、`CALLDESK_DEMO=1`（写入演示种子数据，默认不写）、`CALLDESK_SIP_NO_AUDIO=1`（禁用声卡）、`CALLDESK_SIP_SELFTEST=reg|<号码>` / `CALLDESK_AI_SELFTEST=<分机|test>` / `CALLDESK_SMTP_SELFTEST=host:port:mode`（联调自检）。

### 4. macOS 打包（独立可运行 .app / zip / dmg）

```sh
QTDIR=/path/to/Qt/6.8.3/macos ./scripts/package_macos.sh
```

脚本把 `build-qt/calldesk.app` 复制为 `CallDesk AI.app`，用 `macdeployqt` 拷入 Qt 框架/插件/第三方库（OpenSSL、FFmpeg），清理未用 SQL 驱动、补拷 offscreen 平台插件、ad-hoc 签名，输出到仓库上一级 `dist/`：
- `dist/macOS/CallDesk AI.app`（约 110 MB，自包含，不依赖 Qt 安装目录）
- `dist/CallDesk-AI-<版本>-macOS-<arch>.zip` / `.dmg`（约 45 / 50 MB）

说明：当前为 arm64 单架构、ad-hoc 签名、未公证（首次打开若被 Gatekeeper 拦截：右键 → 打开，或 `xattr -dr com.apple.quarantine "/Applications/CallDesk AI.app"`）。正式发布需 Developer ID 签名 + 公证（`CODESIGN_IDENTITY` 可覆盖签名标识）。

### 5. Windows / Linux 打包

```sh
# Windows（在 Windows 上以 PowerShell 运行；需 windeployqt）
powershell -ExecutionPolicy Bypass -File scripts/package_windows.ps1

# Linux（需 linuxdeployqt 或 QTDIR）
./scripts/package_linux.sh
```

产物（输出到仓库上一级 `dist/`）：
- Windows：`dist/windows/CallDesk-AI/`（自包含目录）+ `CallDesk-AI-<版本>-windows-<arch>.zip`
- Linux：`dist/linux/CallDesk-AI/` + `.tar.gz`；配置 `linuxdeployqt` 时另产出 `.AppImage`

三平台脚本都会拷贝翻译资源（`translations/*.qm`）与许可/第三方声明（`LICENSE`、`COPYING.PJSIP`、`THIRD-PARTY-NOTICES.md`）。

### 6. 国际化（i18n）

- 源码文案经 `lupdate` 提取到 `i18n/calldesk_zh_CN.ts` 与 `i18n/calldesk_en.ts`，`lrelease` 编译为 `.qm` 并随构建部署到 `<exe>/translations/`。
- 界面语言由设置页「界面语言」（`general.language`，`zh-CN` / `en`）控制，重启后生效；运行时按 `<exe>/translations`、`<bundle>/Resources/translations`、`:/translations` 顺序查找 `.qm`。
- 更新翻译：改完文案后 `cmake --build build-qt --target update_translations`，再补译 `i18n/calldesk_en.ts` 中 `type="unfinished"` 的条目并重新构建。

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
