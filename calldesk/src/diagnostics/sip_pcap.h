// SPDX-License-Identifier: GPL-3.0-or-later
// SIP UDP 抓包（PRD 7.7.2）：应用层 hook PJSIP transport 收发的 SIP 明文，合成 Ethernet/IPv4/UDP 写标准 pcap；
// 文件名 sip-YYYYMMDD-HHMM.pcap，达上限滚动；实时摘要 ↑ SEND/RECV + 字节数 + 起始行。
#pragma once

#include <cstdint>
#include <fstream>
#include <string>

namespace calldesk::diagnostics {

struct PcapConfig {
    std::string dir;
    std::string nic = "auto";
    int max_file_mb = 10;
};

class SipPcapWriter {
public:
    SipPcapWriter() = default;
    ~SipPcapWriter();
    SipPcapWriter(const SipPcapWriter&) = delete;
    SipPcapWriter& operator=(const SipPcapWriter&) = delete;

    bool open(const PcapConfig& cfg, std::string* error = nullptr);
    void close();
    bool is_open() const { return out_.is_open(); }
    const PcapConfig& config() const { return cfg_; }

    // 写入一条 SIP 报文：send=true 表示本机发出（↑ SEND），否则收到（↓ RECV）
    bool write_sip(int64_t ts_ms, bool send, const std::string& src_ip, uint16_t src_port,
                   const std::string& dst_ip, uint16_t dst_port, const std::string& payload);

    // 首行摘要（SIP 请求行/状态行）
    static std::string summarize(const std::string& payload);
    // "↑ SEND 512B REGISTER sip:..."
    static std::string feed_line(int64_t ts_ms, bool send, const std::string& payload, size_t bytes);

    std::string current_path() const { return current_path_; }
    int files_created() const { return files_created_; }

private:
    bool ensure_file(int64_t ts_ms);
    void write_global_header();
    PcapConfig cfg_;
    std::ofstream out_;
    std::string current_path_;
    std::string current_stamp_;
    int files_created_ = 0;
    int rotate_index_ = 0;
    int64_t current_size_ = 0;
};

}  // namespace calldesk::diagnostics
