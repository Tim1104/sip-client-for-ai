// SPDX-License-Identifier: GPL-3.0-or-later
// 通话结果 / 结束原因 / 失败阶段枚举与映射（PRD 7.3.11 / 7.4.3 / 附录 A）
#pragma once

#include <string>

namespace calldesk {

// UI 结果标签（call_records.result）
enum class CallResult { AiDone, Answered, Unanswered, Missed, Rejected, Failed, Transferred };

inline std::string to_string(CallResult r) {
    switch (r) {
        case CallResult::AiDone: return "ai_done";
        case CallResult::Answered: return "answered";
        case CallResult::Unanswered: return "unanswered";
        case CallResult::Missed: return "missed";
        case CallResult::Rejected: return "rejected";
        case CallResult::Failed: return "failed";
        case CallResult::Transferred: return "transferred";
    }
    return "answered";
}

// 结束原因 → outcome（PRD 7.3.11，与参考实现 app/relay/events.py 一致）
std::string outcome_for_end_reason(const std::string& end_reason);

// 由 outcome / end_reason / 方向 / 是否接通 / AI 参与推导 UI result
CallResult derive_result(const std::string& direction, const std::string& end_reason,
                         const std::string& outcome, bool connected, bool ai_involved,
                         bool rejected_by_user);

// 该 end_reason 是否属于已知枚举（7.3.11 的 13 种）
bool is_known_end_reason(const std::string& end_reason);

// 有效失败阶段
bool is_valid_failure_stage(const std::string& stage);

}  // namespace calldesk
