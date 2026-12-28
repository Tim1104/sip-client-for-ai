// SPDX-License-Identifier: GPL-3.0-or-later
// 本地摘要与实时洞察生成（PRD 7.2.4 / 6.9.1）：基于已累积的转写分段，用纯规则生成
// 意图分类、情绪（含首尾变化）、关键信息、后续动作与工单号提取；以及通话页「实时洞察」。
// 数据来源以 Q2 结论为准：AI 服务不下发摘要时，由本地规则兜底（不依赖网络、可单测）。
#pragma once

#include <string>
#include <vector>

#include "transcription/transcript_store.h"

namespace calldesk {

// 意图枚举 → 中文标签
std::string intent_label(int intent);

// 情绪枚举 → 中文标签
std::string sentiment_label(int sentiment);

// 基于转写分段生成摘要（覆盖写 summary 各字段）；segments 为空时返回 false 且不改 summary
bool generate_summary(const std::vector<TranscriptSegment>& segments, TranscriptSummary& summary);

// 生成「实时洞察」单行文本（用于通话页 chip，仅展示意图/最新情绪/最新识别实体）；
// 无可用信息时返回空串（UI 显示「暂无洞察」）。
std::string generate_insight_text(const std::vector<TranscriptSegment>& segments);

}  // namespace calldesk
