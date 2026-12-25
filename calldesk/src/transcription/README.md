# src/transcription — 转写与摘要

实时转写事件存储、说话人分段、摘要/信息 tab 数据、搜索高亮的数据侧。

## 导出
- `format_transcript_txt(t, title, mask)`：TXT（标题 + `[mm:ss] 说话人：文本`）；
- `format_transcript_srt(t, mask)` / `srt_timestamp()`：SRT 字幕（序号 / `HH:MM:SS,mmm --> HH:MM:SS,mmm` / 说话人前缀），
  段结束时间取下段起点，末段 +2.5 s，最短 0.5 s；
- `mask_transcript_text()`：脱敏 18 位身份证/16–19 位银行卡数字串（`mask_sensitive_text`）以及 URL → `[链接]`、
  电子邮箱 → `[邮箱]`。通话详情抽屉「导出转写」按扩展名/筛选器输出 TXT 或 SRT。

- 规范：PRD 6.6、7.3
- 里程碑：M3–M4
- 许可：GPL-3.0-or-later（新增源文件请加 `// SPDX-License-Identifier: GPL-3.0-or-later`）
