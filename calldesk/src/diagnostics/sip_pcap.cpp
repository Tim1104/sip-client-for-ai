// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics/sip_pcap.h"

#include <cstdio>
#include <filesystem>
#include <vector>

#include "core/time_util.h"

namespace calldesk::diagnostics {

namespace {

void put_u16(std::string& b, uint16_t v) {
    b.push_back(static_cast<char>(v & 0xff));
    b.push_back(static_cast<char>((v >> 8) & 0xff));
}
void put_u32(std::string& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
bool parse_ipv4(const std::string& ip, uint8_t out[4]) {
    int part = 0, val = 0, digits = 0;
    for (char c : ip) {
        if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            ++digits;
            if (val > 255) return false;
        } else if (c == '.') {
            if (digits == 0 || part >= 3) return false;
            out[part++] = static_cast<uint8_t>(val);
            val = 0;
            digits = 0;
        } else {
            return false;
        }
    }
    if (part != 3 || digits == 0) return false;
    out[3] = static_cast<uint8_t>(val);
    return true;
}
uint16_t ip_checksum(const uint8_t* data, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2) {
        sum += static_cast<uint32_t>((data[i] << 8) | data[i + 1]);
    }
    if (len & 1) sum += static_cast<uint32_t>(data[len - 1] << 8);
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return static_cast<uint16_t>(~sum & 0xffff);
}

}  // namespace

SipPcapWriter::~SipPcapWriter() { close(); }

bool SipPcapWriter::open(const PcapConfig& cfg, std::string* error) {
    close();
    cfg_ = cfg;
    files_created_ = 0;
    rotate_index_ = 0;
    current_size_ = 0;
    current_stamp_.clear();
    if (cfg_.max_file_mb < 1) cfg_.max_file_mb = 1;
    if (cfg_.dir.empty()) return true;  // 内存/禁用
    std::error_code ec;
    std::filesystem::create_directories(cfg_.dir, ec);
    if (ec) {
        if (error) *error = "pcap-dir-failed";
        return false;
    }
    return true;
}

void SipPcapWriter::close() {
    if (out_.is_open()) out_.close();
    out_.clear();
}

void SipPcapWriter::write_global_header() {
    std::string h;
    put_u32(h, 0xa1b2c3d4u);  // little-endian magic
    put_u16(h, 2);
    put_u16(h, 4);
    put_u32(h, 0);
    put_u32(h, 0);
    put_u32(h, 65535);
    put_u32(h, 1);  // LINKTYPE_ETHERNET
    out_.write(h.data(), static_cast<std::streamsize>(h.size()));
    current_size_ += static_cast<int64_t>(h.size());
}

bool SipPcapWriter::ensure_file(int64_t ts_ms) {
    if (cfg_.dir.empty()) return false;
    std::string stamp = date_compact(ts_ms, true) + "-" + hhmm(ts_ms, true);
    if (out_.is_open() && stamp == current_stamp_) return true;
    if (out_.is_open()) out_.close();
    current_stamp_ = stamp;
    std::filesystem::path base = std::filesystem::path(cfg_.dir) / ("sip-" + stamp + ".pcap");
    std::error_code ec;
    while (std::filesystem::exists(base, ec)) {
        ++rotate_index_;
        base = std::filesystem::path(cfg_.dir) /
               ("sip-" + stamp + "-" + std::to_string(rotate_index_) + ".pcap");
    }
    current_path_ = base.string();
    out_.open(current_path_, std::ios::binary | std::ios::trunc);
    if (!out_.is_open()) return false;
    current_size_ = 0;
    write_global_header();
    ++files_created_;
    return true;
}

bool SipPcapWriter::write_sip(int64_t ts_ms, bool send, const std::string& src_ip,
                              uint16_t src_port, const std::string& dst_ip, uint16_t dst_port,
                              const std::string& payload) {
    if (cfg_.dir.empty()) return false;
    uint8_t sip[4], dip[4];
    if (!parse_ipv4(src_ip, sip) || !parse_ipv4(dst_ip, dip)) return false;
    if (payload.size() > 65000) return false;
    // 合成 Ethernet + IPv4 + UDP + payload
    std::string frame;
    frame.append(6, '\x02');  // dst mac
    frame.append(6, '\x02');  // src mac
    put_u16(frame, 0x0800);   // IPv4
    const size_t ip_off = frame.size();
    frame.push_back(0x45);
    frame.push_back(0x00);
    put_u16(frame, static_cast<uint16_t>(20 + 8 + payload.size()));
    put_u16(frame, 0);  // id
    put_u16(frame, 0x4000);  // DF
    frame.push_back(64);  // ttl
    frame.push_back(17);  // UDP
    put_u16(frame, 0);    // checksum 占位
    frame.append(reinterpret_cast<const char*>(sip), 4);
    frame.append(reinterpret_cast<const char*>(dip), 4);
    const uint16_t csum =
        ip_checksum(reinterpret_cast<const uint8_t*>(frame.data() + ip_off), 20);
    frame[ip_off + 10] = static_cast<char>(csum >> 8);
    frame[ip_off + 11] = static_cast<char>(csum & 0xff);
    put_u16(frame, src_port);
    put_u16(frame, dst_port);
    put_u16(frame, static_cast<uint16_t>(8 + payload.size()));
    put_u16(frame, 0);  // UDP checksum 0（允许）
    frame += payload;

    const int64_t limit = static_cast<int64_t>(cfg_.max_file_mb) * 1024 * 1024;
    if (out_.is_open() && current_size_ > 0 && current_size_ + 16 + static_cast<int64_t>(frame.size()) > limit) {
        out_.close();
        ++rotate_index_;
        const std::filesystem::path base = std::filesystem::path(cfg_.dir) /
            ("sip-" + current_stamp_ + "-" + std::to_string(rotate_index_) + ".pcap");
        current_path_ = base.string();
        out_.open(current_path_, std::ios::binary | std::ios::trunc);
        if (!out_.is_open()) return false;
        current_size_ = 0;
        write_global_header();
        ++files_created_;
    }
    if (!out_.is_open() && !ensure_file(ts_ms)) return false;

    std::string rec;
    const int64_t sec = ts_ms >= 0 ? ts_ms / 1000 : 0;
    int64_t usec = ts_ms >= 0 ? ts_ms % 1000 : 0;
    if (usec < 0) usec += 1000;
    put_u32(rec, static_cast<uint32_t>(sec));
    put_u32(rec, static_cast<uint32_t>(usec * 1000));
    put_u32(rec, static_cast<uint32_t>(frame.size()));
    put_u32(rec, static_cast<uint32_t>(frame.size()));
    rec += frame;
    out_.write(rec.data(), static_cast<std::streamsize>(rec.size()));
    out_.flush();
    current_size_ += static_cast<int64_t>(rec.size());
    (void)send;
    return true;
}

std::string SipPcapWriter::summarize(const std::string& payload) {
    std::string first = payload;
    const size_t eol = first.find_first_of("\r\n");
    if (eol != std::string::npos) first = first.substr(0, eol);
    if (first.size() > 96) first = first.substr(0, 96) + "…";
    return first;
}

std::string SipPcapWriter::feed_line(int64_t ts_ms, bool send, const std::string& payload,
                                     size_t bytes) {
    CivilTime t = civil_from_ms_local(ts_ms);
    char tb[16];
    std::snprintf(tb, sizeof(tb), "%02d:%02d:%02d", t.hour, t.minute, t.second);
    return std::string(tb) + " " + (send ? "↑ SEND " : "↓ RECV ") + std::to_string(bytes) + "B " +
           summarize(payload);
}

}  // namespace calldesk::diagnostics
