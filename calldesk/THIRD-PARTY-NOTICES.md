# 第三方组件与许可声明（THIRD-PARTY-NOTICES）

> 本文件随安装包与源码发布。状态列为「已引入 / 计划引入」。新增依赖必须同步本表与 SBOM，并确保与 GPL-3.0-or-later 兼容（PRD 3.3.5 第 7 条）。

| 组件 | 用途 | 许可 | 状态 |
| --- | --- | --- | --- |
| PJSIP (pjproject) 2.14+ | SIP 信令与媒体栈（动态/静态链接，GPL 版） | GPL-2.0-or-later（可选 Teluu 商业许可） | 计划引入（M1）；许可全文见 `COPYING.PJSIP`，许可证文本见 `third_party/COPYING.GPL-2.0` |
| Qt 6 | UI、网络、WebSocket、SQL、多媒体 | LGPL-3.0 / GPL-3.0 / 商业（本项目按 GPL-3.0-or-later 使用） | 计划引入（M1）；LGPLv3 文本见 `docs/licenses/COPYING.LGPL-3.0` |
| OpenSSL 3 | TLS / 证书 | Apache-2.0 | 计划引入（M1） |
| Opus | 音频编码 | BSD-3-Clause | 计划引入（M1） |
| libsrtp | SRTP | BSD-3-Clause | 计划引入（M1） |
| WebRTC Audio Processing | AEC / NS / AGC | BSD-3-Clause | 计划引入（M1） |
| SQLite | 本地数据 | Public Domain | 计划引入（M1） |
| libcurl | HTTPS（遥测、更新、SMTP） | curl License（MIT 类） | 计划引入（M5） |
| libsndfile | 录音 WAV 写入 | LGPL-2.1 | 计划引入（M3） |
| LAME (libmp3lame) | 录音 MP3 编码（可选，`CALLDESK_WITH_MP3=OFF` 可禁用） | LGPL-2.0 | 已引入 |
| Sparkle 2 | macOS 更新 | MIT | 计划引入（M6） |
| WinSparkle | Windows 更新 | MIT | 计划引入（M6） |

**明确不引入**：Npcap OEM 等专有驱动（改用应用层抓包写 pcap，PRD 7.7.2）、G.729 / AMR 等专利编码（默认不启用）、任何闭源原生 SDK 链接进客户端进程。

**PJSIP 说明**：PJSIP 为 GPLv2-or-later 与 Teluu 商业许可双许可。本项目客户端整体按 GPL-3.0-or-later 开源发布，依 PJSIP 的 "or later" 条款使用；如未来发布闭源版本，须先取得 Teluu 商业许可或替换 SIP 栈（PRD 3.3.3 / 3.3.5）。
