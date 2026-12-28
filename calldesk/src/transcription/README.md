# src/transcription — 转写与摘要

实时转写事件存储、说话人分段、摘要/信息 tab 数据、搜索高亮的数据侧。

## 导出
- `format_transcript_txt(t, title, mask)`：TXT（标题 + `[mm:ss] 说话人：文本`）；
- `format_transcript_srt(t, mask)` / `srt_timestamp()`：SRT 字幕（序号 / `HH:MM:SS,mmm --> HH:MM:SS,mmm` / 说话人前缀），
  段结束时间取下段起点，末段 +2.5 s，最短 0.5 s；
- `mask_transcript_text()`：脱敏 18 位身份证/16–19 位银行卡数字串（`mask_sensitive_text`）以及 URL → `[链接]`、
  电子邮箱 → `[邮箱]`。通话详情抽屉「导出转写」按扩展名/筛选器输出 TXT 或 SRT。

## 本地摘要与洞察（Q2 本地兜底）
- `summary_generator.{h,cpp}`：AI 服务不下发摘要时的本地规则兜底——`generate_summary` 基于转写分段生成
  `TranscriptSummary`（意图分类 咨询/下单/售后/报修/投诉/催单/预约/其他、情绪含首尾变化、关键信息
  [工单号/订单号/脱敏电话/金额]、规则建议后续动作、工单号提取）；`generate_insight_text` 生成通话页
  「实时洞察」单行文本（意图 + 情绪 + 最新工单/订单 + 脱敏电话）。`AppController` 在通话结束落库时
  生成摘要、实时转写时刷新洞察；纯规则、零依赖、可单测（`tests/test_summary.cpp`）。

- 规范：PRD 6.6、7.2.4、7.3
- 里程碑：M3–M4
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）
