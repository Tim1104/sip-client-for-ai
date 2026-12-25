# src/diagnostics — 日志与诊断

日志分级/模块/滚动/脱敏、SIP UDP 抓包（应用层 hook 写 pcap，免驱动）、诊断包导出、实时控制台。

- 规范：PRD 6.10.7、7.7
- 里程碑：M6
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）

## 已实现（M6 测试通过）
- `diag_log.{h,cpp}`：分级（error<warn<info<debug<trace）/模块（app/sip/udp/rtp/ai/asr/ui）过滤、
  `calldesk-YYYYMMDD.log` 按日与按大小滚动（`.1.log`…）、保留期清理（`diag.keep_days`，不动 incidents）、
  脱敏（Authorization/Bearer、X-SIP-Caller、response/nonce/password/secret/token/api_key/授权码 → `****`，11 位手机号中间四位）、
  异常窗口保留（incidents/inc-YYYYMMDD-HHMMSS/log.txt + meta.json）、实时缓冲（清空不影响磁盘）。
- `sip_pcap.{h,cpp}`：应用层 hook SIP 报文 → 合成 Ethernet/IPv4/UDP 标准 pcap（linktype 1），
  `sip-YYYYMMDD-HHMM.pcap` 按分钟/大小滚动；摘要 `↑ SEND/↓ RECV + 字节 + 起始行`。
- `zip_writer.{h,cpp}`：极简 store（无压缩）ZIP 写入/读取（UTF-8 文件名、CRC32、中央目录、空包可读），
  UI 层 `ui::write_zip` 委托至此，无第三方依赖。
- `diag_bundle.{h,cpp}`：诊断包（PRD 7.7.3）`diag-YYYYMMDD-HHMMSS.zip`，含
  `manifest.json`（schema/版本/构建/平台/节点/时间/原因/文件清单/摘要）、`sysinfo.json`（由 UI 层 `collect_sysinfo`
  组装 OS/内核/架构/内存/磁盘/网卡 IP 脱敏/音频设备）、`config.json`（凭证类键移除，`*_ref` 保留，Bearer 令牌遮蔽）、
  `logs/`、`pcap/`、`incidents/`、`ai/`、`transcript.txt`：
  - 手动导出：最近 `calldesk-*.log`（按字节预算，无磁盘日志回退内存实时缓冲）+ `incidents/*` + 全部 pcap；
  - 单通导出（`single_call`）：按 `[from_ms, to_ms]` 裁剪日志与 AI 事件、pcap 报文级裁剪（`pcap_filter_window`，
    保留全局头、返回窗口内报文数）、附脱敏转写文本与段数；
  - sysinfo IP 脱敏：IPv4 保留前两段、IPv6 保留前两组，回环地址原样；同名 zip 追加 `-2/-3`。
  - `AppController::export_diag_bundle` 补齐日志/抓包目录（`diagDir`、`diagDir/pcap`）、版本平台、配置快照与实时缓冲，
    并写 `DIAG_BUNDLE_EXPORTED / DIAG_BUNDLE_FAILED` 日志；抓包由 `AppController` 按 `diag.sip_capture` 统一打开/关闭。
- 单测（`tests/test_diagnostics.cpp`）：zip 读写往返、配置脱敏/Bearer 遮蔽、IP 脱敏、pcap 时间窗裁剪、
  手动与单通诊断包内容/冲突命名/预算裁剪。
- 未完成：异常崩溃自动导出诊断包（minidump / 崩溃后打包）；诊断包导出前的用户确认弹窗（抓包含号码与信令原文提示）。
