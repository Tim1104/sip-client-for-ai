// SPDX-License-Identifier: GPL-3.0-or-later
// 诊断包（PRD 7.7.3）：diag-YYYYMMDD-HHMMSS.zip
//   manifest.json / sysinfo.json / config.json（脱敏）/ logs/ / pcap/ / incidents/ / ai/
// 纯 C++17（无 Qt）：目录扫描、日志时间窗裁剪、pcap 报文级裁剪、zip 打包。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/json.h"
#include "diagnostics/diag_log.h"

namespace calldesk::diagnostics {

struct BundleRequest {
    std::string reason = "manual";  // manual | call | incident
    int64_t now_ms = 0;             // 0 时取系统时间
    std::string diag_dir;           // 调试日志目录（calldesk-*.log、incidents/）
    std::string pcap_dir;           // 抓包目录（空则同 diag_dir，并探测 diag_dir/pcap）
    std::string app_version;
    std::string build;
    std::string platform;
    std::string arch;
    std::string instance_id;
    std::string node_name;
    bool sip_capture_on = false;
    bool debug_log_on = false;
    Json settings_snapshot = Json::object();  // settings root（导出前脱敏）
    Json sysinfo = Json::object();            // OS/版本/网卡/音频设备等（UI 层组装）
    std::vector<DiagEntry> recent_entries;    // 内存实时缓冲（单通/无磁盘日志时使用）

    // 单通导出（reason=call）：时间窗 [from_ms, to_ms]，附该通转写与 AI 事件摘要
    bool single_call = false;
    int64_t from_ms = 0;
    int64_t to_ms = 0;
    std::string call_id;
    std::string record_id;
    std::string number;
    std::string transcript_text;              // 已脱敏的转写文本
    int transcript_segments = 0;

    size_t max_log_bytes = 20u * 1024u * 1024u;
    size_t max_pcap_bytes = 20u * 1024u * 1024u;
};

struct BundleResult {
    bool ok = false;
    std::string path;
    std::string zip_name;
    uint64_t size_bytes = 0;
    int log_files = 0;
    uint64_t log_bytes = 0;
    int pcap_files = 0;
    int pcap_packets = 0;
    int incident_dirs = 0;
    int ai_events = 0;
    std::string error;
};

// diag-YYYYMMDD-HHMMSS.zip（本地时间）
std::string diag_bundle_name(int64_t now_ms);

// 生成诊断包
BundleResult build_diag_bundle(const BundleRequest& req);

// 配置脱敏：递归移除含密钥/令牌/口令/授权码（以及 password/token/secret/api_key 等）的键；
// 钥匙串引用（*_ref）保留（仅为引用，不含明文凭证）
Json sanitize_settings_for_diag(const Json& settings);

// 单通导出：pcap 按 [from_ms, to_ms] 报文级裁剪，返回新的 pcap 字节（保留全局头）；packets_out=窗口内报文数
std::string pcap_filter_window(const std::string& pcap_bytes, int64_t from_ms, int64_t to_ms,
                               int* packets_out);

// sysinfo 网络接口脱敏：IPv4 保留前两段（127.x 回环原样），IPv6 保留前两组
std::string mask_ip_for_sysinfo(const std::string& ip);

}  // namespace calldesk::diagnostics
