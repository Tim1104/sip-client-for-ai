// SPDX-License-Identifier: GPL-3.0-or-later
// 通话记录模型（PRD 7.8.2 call_records + 7.8.4 对齐 call_reports 的列）
#pragma once

#include <cstdint>
#include <string>

namespace calldesk {

struct CallRecord {
    std::string id;                 // c-xxxxxxxx（内部通话 ID）
    std::string call_id;            // SIP Call-ID
    std::string direction;          // in | out
    std::string number;             // 对端号码
    std::string number_masked;
    std::string contact_id;
    std::string contact_name;       // 查询时 LEFT JOIN contacts 得到（不入 call_records）
    std::string result = "answered";
    int duration_sec = 0;
    int ring_sec = 0;
    int64_t started_at = 0;         // epoch ms
    int64_t ended_at = 0;
    std::string account_id;
    std::string agent_ext;
    bool ai_involved = false;
    int ai_duration_sec = 0;
    std::string transfer_target;
    std::string recording_id;
    std::string transcript_status = "none";  // none/pending/processing/done/failed
    std::string mail_status = "none";        // none/pending/sending/sent/failed
    int64_t created_at = 0;

    // 对齐 call_reports（遥测 / 7.8.4）
    std::string attempt_key;
    std::string caller_kind = "unknown";
    std::string called;
    std::string outcome;
    std::string end_reason;
    int sip_final_status = 0;
    std::string failure_stage;
    std::string error_class;
    int in_business_hours = -1;  // -1 = null
    int config_version = -1;     // -1 = null
    int backend_connect_ms = -1;
    int first_audio_ms = -1;
    int user_turns = 0;
    int ai_responses = 0;
    int interruptions = 0;
    std::string tool_calls_json = "{}";
    bool transfer_requested = false;
    std::string transfer_trigger;
    std::string transfer_result;
    int transfer_attempts = 0;
    std::string transfer_method;
    std::string codec;
    int rx_packets = 0;
    int tx_packets = 0;
    int rx_lost = 0;
    double jitter_ms = 0.0;
    std::string summary_json;
};

}  // namespace calldesk
