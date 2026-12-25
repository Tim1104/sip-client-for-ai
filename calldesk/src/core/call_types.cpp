// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/call_types.h"

namespace calldesk {

std::string outcome_for_end_reason(const std::string& end_reason) {
    if (end_reason == "caller_hangup" || end_reason == "ai_hangup" ||
        end_reason == "max_duration") {
        return "completed";
    }
    if (end_reason == "transferred") return "transferred";
    if (end_reason == "busy" || end_reason == "duplicate_caller" ||
        end_reason == "ai_unavailable_redirected" || end_reason == "ai_unavailable_no_target") {
        return "rejected";
    }
    if (end_reason == "backend_disconnected" || end_reason == "setup_error" ||
        end_reason == "error") {
        return "failed";
    }
    if (end_reason == "shutdown" || end_reason == "process_restart") return "interrupted";
    return "failed";
}

bool is_known_end_reason(const std::string& r) {
    static const char* kKnown[] = {"caller_hangup",
                                   "ai_hangup",
                                   "max_duration",
                                   "transferred",
                                   "busy",
                                   "duplicate_caller",
                                   "ai_unavailable_redirected",
                                   "ai_unavailable_no_target",
                                   "backend_disconnected",
                                   "setup_error",
                                   "error",
                                   "shutdown",
                                   "process_restart"};
    for (const char* k : kKnown) {
        if (r == k) return true;
    }
    return false;
}

bool is_valid_failure_stage(const std::string& stage) {
    return stage == "backend_connect" || stage == "media_setup" || stage == "answer" ||
           stage == "in_call" || stage == "transfer" || stage == "cleanup";
}

CallResult derive_result(const std::string& direction, const std::string& end_reason,
                         const std::string& outcome, bool connected, bool ai_involved,
                         bool rejected_by_user) {
    if (end_reason == "transferred" || outcome == "transferred") return CallResult::Transferred;
    if (rejected_by_user) return CallResult::Rejected;
    if (!connected) {
        if (outcome == "failed" || outcome == "interrupted") return CallResult::Failed;
        if (direction == "in") {
            // busy / duplicate_caller / ai_unavailable_* → 拒接；其余未接通 → 未接
            if (outcome == "rejected" && !end_reason.empty()) return CallResult::Rejected;
            return CallResult::Missed;
        }
        // 呼出未接通：被拒 → rejected；无应答（end_reason 为空）→ unanswered；其余 → failed
        if (outcome == "rejected") return CallResult::Rejected;
        if (end_reason.empty()) return CallResult::Unanswered;
        return CallResult::Failed;
    }
    if (outcome == "failed" || outcome == "interrupted") return CallResult::Failed;
    if (direction == "in" && ai_involved) return CallResult::AiDone;
    return CallResult::Answered;
}

}  // namespace calldesk
