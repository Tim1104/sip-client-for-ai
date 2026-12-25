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
- 未完成：接入 PJSIP transport 实体（待 PJSIP 适配器）；诊断包 zip 导出与抓包/日志勾选 UI；minidump。
