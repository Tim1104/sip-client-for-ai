// SPDX-License-Identifier: GPL-3.0-or-later
// SIP 适配层公共类型（不含任何 PJSIP 类型：业务/UI 只依赖本文件与 ISipEngine）
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace calldesk::sip {

enum class Transport { Udp, Tcp, Tls };
enum class SrtpMode { Optional, Off, Mandatory };
enum class SipMode { Off, PreferSrv, SrvOnly };
enum class ProxyAuth { Same, Separate, None };
enum class ProxyMedia { SipOnly, SipRtp };

inline std::string to_string(Transport v) {
    switch (v) {
        case Transport::Udp: return "udp";
        case Transport::Tcp: return "tcp";
        case Transport::Tls: return "tls";
    }
    return "udp";
}
inline Transport transport_from_string(const std::string& s) {
    if (s == "tcp") return Transport::Tcp;
    if (s == "tls") return Transport::Tls;
    return Transport::Udp;
}
inline std::string to_string(SrtpMode v) {
    switch (v) {
        case SrtpMode::Optional: return "optional";
        case SrtpMode::Off: return "off";
        case SrtpMode::Mandatory: return "mandatory";
    }
    return "optional";
}
inline SrtpMode srtp_from_string(const std::string& s) {
    if (s == "off") return SrtpMode::Off;
    if (s == "mandatory") return SrtpMode::Mandatory;
    return SrtpMode::Optional;
}
inline std::string to_string(SipMode v) {
    switch (v) {
        case SipMode::Off: return "off";
        case SipMode::PreferSrv: return "srv_prefer";
        case SipMode::SrvOnly: return "srv_only";
    }
    return "srv_prefer";
}
inline SipMode srv_mode_from_string(const std::string& s) {
    if (s == "off") return SipMode::Off;
    if (s == "srv_only") return SipMode::SrvOnly;
    return SipMode::PreferSrv;
}
inline std::string to_string(ProxyAuth v) {
    switch (v) {
        case ProxyAuth::Same: return "same";
        case ProxyAuth::Separate: return "separate";
        case ProxyAuth::None: return "none";
    }
    return "same";
}
inline ProxyAuth proxy_auth_from_string(const std::string& s) {
    if (s == "separate") return ProxyAuth::Separate;
    if (s == "none") return ProxyAuth::None;
    return ProxyAuth::Same;
}
inline std::string to_string(ProxyMedia v) {
    return v == ProxyMedia::SipRtp ? "sip_rtp" : "sip_only";
}
inline ProxyMedia proxy_media_from_string(const std::string& s) {
    return s == "sip_rtp" ? ProxyMedia::SipRtp : ProxyMedia::SipOnly;
}

// PRD 7.8.1 accounts 表字段
struct Account {
    std::string id;                 // acc_1…
    std::string name;               // #accName
    std::string type = "pbx";       // pbx | trunk | intercom
    bool enabled = true;            // #accEnabled
    bool is_default_outbound = false;
    std::string display;            // #accDisplay Caller ID
    std::string username;           // #accUser
    std::string secret_ref;         // 钥匙串键名（密码不落库）
    std::string domain;             // #accDomain
    std::string server;             // #accServer sip:host:port
    Transport transport = Transport::Udp;
    SrtpMode srtp = SrtpMode::Optional;
    int reg_expires = 300;          // 60–3600
    int keepalive = 30;             // 10–300
    std::string stun;               // #accStun stun:host:port
    bool srv_on = false;
    std::string srv_domain;
    SipMode srv_mode = SipMode::PreferSrv;
    bool ob_on = false;
    std::string ob_proxy;           // #accOutbound
    ProxyAuth ob_auth = ProxyAuth::Same;
    ProxyMedia ob_media = ProxyMedia::SipOnly;
    std::string ob_username;
    std::string ob_secret_ref;
    std::vector<std::string> codecs{"PCMA", "opus", "G722", "PCMU"};
    std::string prefix;
    int max_concurrency = 1;        // 1 / 2 / 4
    bool auto_answer = false;       // 来电自动接听（人工）
    bool ai_auto_receive = false;   // AI 自动接待
};

enum class RegState { Disabled, Registering, Registered, Failed, Expired };

inline std::string to_string(RegState s) {
    switch (s) {
        case RegState::Disabled: return "disabled";
        case RegState::Registering: return "registering";
        case RegState::Registered: return "registered";
        case RegState::Failed: return "failed";
        case RegState::Expired: return "expired";
    }
    return "disabled";
}

struct RegRuntime {
    RegState state = RegState::Disabled;
    int code = 0;
    std::string reason;
    int64_t registered_at_ms = 0;
    int last_rtt_ms = -1;
    std::string last_error;
    int expires = 300;
};

enum class CallState { Idle, Incoming, Dialing, Ringing, Connected, Held, Transferring, Ended };

inline std::string to_string(CallState s) {
    switch (s) {
        case CallState::Idle: return "IDLE";
        case CallState::Incoming: return "INCOMING";
        case CallState::Dialing: return "DIALING";
        case CallState::Ringing: return "RINGING";
        case CallState::Connected: return "CONNECTED";
        case CallState::Held: return "HELD";
        case CallState::Transferring: return "TRANSFERRING";
        case CallState::Ended: return "ENDED";
    }
    return "IDLE";
}

struct CallInfo {
    std::string call_id;      // 内部 c-xxxxxxxx
    std::string sip_call_id;
    std::string account_id;
    std::string direction;    // in | out
    std::string peer_number;
    std::string to_number;
    CallState state = CallState::Idle;
    bool muted = false;
    int64_t created_at_ms = 0;
    int64_t connected_at_ms = 0;
    int64_t ended_at_ms = 0;
    int sip_final_status = 0;
    std::string end_reason;   // 7.3.11 枚举或空
    std::string transfer_target;
    bool remote_held = false;
};

enum class TransferOutcome { None, InProgress, Succeeded, Failed };

struct TestResult {
    bool ok = false;
    int sip_code = 0;
    int rtt_ms = -1;
    std::string message;      // 直接可展示（Toast）文案
    std::string error_code;   // e.g. SIP_REG_FAILED / SIP_DNS_SRV_FAILED / timeout
};

}  // namespace calldesk::sip
