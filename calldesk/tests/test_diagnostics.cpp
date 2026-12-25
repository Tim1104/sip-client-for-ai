// SPDX-License-Identifier: GPL-3.0-or-later
// M6 测试：调试日志（分级/模块过滤、脱敏、按日文件与滚动、保留期清理、异常窗口保留、实时缓冲）与 SIP pcap 抓包。
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/time_util.h"
#include "diagnostics/diag_log.h"
#include "diagnostics/sip_pcap.h"
#include "storage/database.h"
#include "storage/settings.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::diagnostics;

namespace {

int g_diag_seq = 0;
std::string diag_tmp(const std::string& tag) {
    const auto p = std::filesystem::temp_directory_path() /
                   ("calldesk-diag-" + tag + "-" + std::to_string(++g_diag_seq));
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);
    return p.string();
}
std::string read_file(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}
uint32_t rd32(const std::string& s, size_t off) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<unsigned char>(s[off + i])) << (8 * i);
    return v;
}
uint16_t rd16(const std::string& s, size_t off) {
    return static_cast<uint16_t>(static_cast<unsigned char>(s[off]) |
                                 (static_cast<unsigned char>(s[off + 1]) << 8));
}

}  // namespace

TEST(diag_log_filter_format_and_redaction) {
    CHECK_EQ(std::string(level_name(LogLevel::Error)), std::string("ERROR"));
    CHECK_EQ(std::string(level_name(LogLevel::Trace)), std::string("TRACE"));
    LogLevel lv;
    CHECK(parse_level("warn", &lv));
    CHECK(lv == LogLevel::Warn);
    CHECK(parse_level("TRACE", &lv));
    CHECK(lv == LogLevel::Trace);
    CHECK(!parse_level("verbose", &lv));
    CHECK(is_valid_module("sip"));
    CHECK(is_valid_module("asr"));
    CHECK(is_valid_module("ui"));
    CHECK(!is_valid_module("bogus"));

    // 脱敏
    const std::string raw =
        "Authorization: Bearer sipn_secret_token password=hunter2 X-SIP-Caller: 13800135621 "
        "response=abcd1234 nonce=xyz987 mail pass=mailpass caller 13800135621 token=abc";
    const std::string red = redact_log_text(raw, true);
    CHECK(red.find("sipn_secret_token") == std::string::npos);
    CHECK(red.find("hunter2") == std::string::npos);
    CHECK(red.find("13800135621") == std::string::npos);
    CHECK(red.find("abcd1234") == std::string::npos);
    CHECK(red.find("xyz987") == std::string::npos);
    CHECK(red.find("mailpass") == std::string::npos);
    CHECK(red.find("138****5621") != std::string::npos);
    CHECK(red.find("****") != std::string::npos);
    CHECK(red.find("caller") != std::string::npos);
    CHECK(redact_log_text("api_key=sk-123 Bearer abc.def", true).find("sk-123") == std::string::npos);
    CHECK(redact_log_text("api_key=sk-123 Bearer abc.def", true).find("abc.def") == std::string::npos);
    CHECK_EQ(redact_log_text(raw, false), raw);
    // 非敏感文本不被误伤
    CHECK_EQ(redact_log_text("REGISTER sip:pbx.example.com SIP/2.0 code=200", true),
             std::string("REGISTER sip:pbx.example.com SIP/2.0 code=200"));

    // 分级/模块过滤 + 格式 + 内存缓冲
    DiagLog log;
    DiagConfig cfg;
    cfg.dir.clear();  // 仅内存
    cfg.modules = {"sip", "ai"};
    cfg.level = "debug";
    CHECK(log.open(cfg));
    const int64_t t = 1766628000123LL;
    CHECK(log.debug("sip", "REGISTER sent", t));
    CHECK(!log.trace("sip", "too verbose", t));  // trace < debug 被过滤
    CHECK(!log.info("rtp", "module off", t));    // 模块未勾选
    CHECK(log.warn("ai", "ws reconnect 1/3", t + 1000));
    CHECK(log.error("sip", "REGISTER failed code=500", t + 2000));
    const auto entries = log.recent_entries();
    CHECK_EQ(entries.size(), static_cast<size_t>(3));
    const std::string line = log.format_entry(entries[0]);
    CHECK(line.rfind("2025-12-25 ", 0) == 0);  // 本地时区下日期仍为 12-25（UTC+8 为 10:00）
    CHECK(line.find(".123 [DEBUG] [sip] REGISTER sent") != std::string::npos);
    CHECK_EQ(entries[1].level, LogLevel::Warn);
    CHECK_EQ(entries[2].message, std::string("REGISTER failed code=500"));
    log.clear_console_buffer();
    CHECK(log.recent_entries().empty());
}

TEST(diag_log_files_rotation_cleanup_and_incidents) {
    const std::string dir = diag_tmp("files");
    const int64_t t0 = 1766628000000LL;
    DiagLog log;
    DiagConfig cfg;
    cfg.dir = dir;
    cfg.modules = {"app", "sip", "ai"};
    cfg.level = "info";
    cfg.size_mb = 1;
    cfg.redact = true;
    cfg.keep_days = 7;
    CHECK(log.open(cfg));
    // 写入按日文件，格式与脱敏落盘
    CHECK(log.info("sip", "REGISTER Authorization: Bearer supersecret caller 13800135621", t0));
    CHECK(log.error("ai", "ws closed", t0 + 5000));
    CHECK(!log.debug("sip", "filtered debug", t0 + 6000));  // level=info 过滤 debug
    const std::string day_file = (std::filesystem::path(dir) / ("calldesk-" + date_compact(t0, true) + ".log")).string();
    CHECK_EQ(log.current_log_path(), day_file);
    std::string content = read_file(day_file);
    CHECK(content.find("[INFO] [sip] REGISTER Authorization: **** caller 138****5621") != std::string::npos);
    CHECK(content.find("supersecret") == std::string::npos);
    CHECK(content.find("[ERROR] [ai] ws closed") != std::string::npos);
    CHECK(content.find("filtered debug") == std::string::npos);

    // 异常保留：复制 [T-30s, T+2min] 窗口 + meta.json
    CHECK(log.capture_incident("ai_connect_timeout", t0 + 5000, "c-12345678"));
    const std::string inc = log.last_incident_dir();
    CHECK(inc.find("incidents") != std::string::npos);
    const std::string inc_log = read_file(inc + "/log.txt");
    CHECK(inc_log.find("ws closed") != std::string::npos);
    CHECK(inc_log.find("REGISTER Authorization") != std::string::npos);
    const std::string meta = read_file(inc + "/meta.json");
    CHECK(meta.find("\"type\": \"ai_connect_timeout\"") != std::string::npos);
    CHECK(meta.find("\"call_id\": \"c-12345678\"") != std::string::npos);
    CHECK(meta.find(iso8601_utc(t0 + 5000)) != std::string::npos);

    // 滚动：单文件 1 MB 上限 → 写满后生成 .1.log 且新文件有 pcap/日志头
    std::string big(200000, 'x');
    for (int i = 0; i < 8; ++i) {
        CHECK(log.info("app", "chunk " + std::to_string(i) + " " + big, t0 + 10000 + i));
    }
    bool has_rotated = false;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        const std::string n = e.path().filename().string();
        if (n.find(".1.log") != std::string::npos) has_rotated = true;
    }
    CHECK(has_rotated);
    // 跨日切换文件
    const int64_t next_day = t0 + 86400000LL;
    CHECK(log.info("sip", "next day line", next_day));
    const std::string day2 = (std::filesystem::path(dir) / ("calldesk-" + date_compact(next_day, true) + ".log")).string();
    CHECK(std::filesystem::exists(day2));
    CHECK(read_file(day2).find("next day line") != std::string::npos);

    // 保留期清理：只删普通日志，不动 incidents
    const std::string old_file = (std::filesystem::path(dir) / "calldesk-20200101.log").string();
    { std::ofstream f(old_file); f << "old\n"; }
    const int removed = log.cleanup_old_logs(t0 + 30LL * 86400000LL);
    CHECK(removed >= 2);  // 旧日志（含滚动文件）按保留期删除
    CHECK(!std::filesystem::exists(old_file));
    CHECK(std::filesystem::exists(inc + "/meta.json"));  // 异常保留不受普通清理影响
    CHECK(!std::filesystem::exists(day_file));
    log.close();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(diag_settings_load_defaults) {
    Database db;
    db.open(":memory:");
    db.migrate();
    SettingsStore s{db};
    s.load();
    DiagConfig c = DiagConfig::load(s);
    CHECK_EQ(c.level, std::string("debug"));
    CHECK_EQ(c.size_mb, 50);
    CHECK_EQ(c.keep_days, 7);
    CHECK(c.redact);
    CHECK(c.incident_keep);
    CHECK(!c.sip_on);
    CHECK_EQ(c.modules.size(), static_cast<size_t>(5));
    CHECK(c.modules.count("sip") == 1);
    CHECK(c.modules.count("app") == 0);
    s.set("diag.level", Json("warn"));
    s.set("diag.modules", Json("[\"sip\",\"app\",\"bogus\"]"));
    s.set("diag.size_mb", Json(10));
    s.set("diag.keep_days", Json(3));
    s.set("diag.redact", Json(false));
    s.set("diag.sip_on", Json(true));
    DiagConfig c2 = DiagConfig::load(s);
    CHECK_EQ(c2.level, std::string("warn"));
    CHECK_EQ(c2.modules.size(), static_cast<size_t>(2));
    CHECK(c2.modules.count("sip") == 1);
    CHECK(c2.modules.count("app") == 1);
    CHECK_EQ(c2.size_mb, 10);
    CHECK_EQ(c2.keep_days, 3);
    CHECK(!c2.redact);
    CHECK(c2.sip_on);
}

TEST(sip_pcap_writer_and_feed_summary) {
    const std::string dir = diag_tmp("pcap");
    const int64_t t0 = 1766628000000LL;
    SipPcapWriter w;
    PcapConfig cfg;
    cfg.dir = dir;
    cfg.max_file_mb = 1;
    CHECK(w.open(cfg));
    const std::string reg =
        "REGISTER sip:pbx.example.com SIP/2.0\r\nVia: SIP/2.0/UDP 192.168.1.10:5060\r\n"
        "From: <sip:8001@pbx.example.com>\r\nAuthorization: Digest response=\"abcd\"\r\n"
        "Content-Length: 0\r\n\r\n";
    CHECK(w.write_sip(t0, true, "192.168.1.10", 5060, "192.168.1.20", 5060, reg));
    const std::string ok = "SIP/2.0 200 OK\r\nCall-ID: x\r\n\r\n";
    CHECK(w.write_sip(t0 + 1000, false, "192.168.1.20", 5060, "192.168.1.10", 5060, ok));
    const std::string path = w.current_path();
    CHECK(path.find("sip-") != std::string::npos);
    CHECK(path.find(".pcap") != std::string::npos);
    const std::string bytes = read_file(path);
    CHECK(bytes.size() > 24);
    if (bytes.size() >= 24) {
        CHECK_EQ(rd32(bytes, 0), 0xa1b2c3d4u);
        CHECK_EQ(rd16(bytes, 4), static_cast<uint16_t>(2));
        CHECK_EQ(rd16(bytes, 6), static_cast<uint16_t>(4));
        CHECK_EQ(rd32(bytes, 20), 1u);  // LINKTYPE_ETHERNET
        // 第一条记录
        const size_t rec = 24;
        const uint32_t incl = rd32(bytes, rec + 8);
        CHECK_EQ(rd32(bytes, rec + 4), 0u);  // usec = 0（毫秒为 000）
        CHECK(incl > 14 + 20 + 8);
        CHECK_EQ(rd16(bytes, rec + 16 + 12), static_cast<uint16_t>(0x0800));
        // IPv4 协议 UDP、源/目的端口 5060、payload 含 REGISTER
        const size_t ip = rec + 16 + 14;
        CHECK_EQ(static_cast<unsigned char>(bytes[ip]), 0x45);
        CHECK_EQ(static_cast<unsigned char>(bytes[ip + 9]), 17);
        CHECK_EQ(rd16(bytes, ip + 20), static_cast<uint16_t>(5060));
        CHECK_EQ(rd16(bytes, ip + 22), static_cast<uint16_t>(5060));
        const std::string payload = bytes.substr(ip + 28, incl - 14 - 20 - 8);
        CHECK(payload.find("REGISTER sip:pbx.example.com SIP/2.0") == 0);
        // 第二条记录存在（状态行）
        const size_t rec2 = rec + 16 + incl;
        if (bytes.size() > rec2 + 16) {
            const std::string payload2 = bytes.substr(rec2 + 16 + 14 + 28);
            CHECK(payload2.find("SIP/2.0 200 OK") == 0);
        }
    }
    // 摘要与实时控制台行
    CHECK_EQ(SipPcapWriter::summarize(reg), std::string("REGISTER sip:pbx.example.com SIP/2.0"));
    CHECK_EQ(SipPcapWriter::summarize(ok), std::string("SIP/2.0 200 OK"));
    const std::string feed = SipPcapWriter::feed_line(t0, true, reg, reg.size());
    CHECK(feed.find("↑ SEND ") != std::string::npos);
    CHECK(feed.find(std::to_string(reg.size()) + "B REGISTER sip:") != std::string::npos);
    CHECK(SipPcapWriter::feed_line(t0, false, ok, ok.size()).find("↓ RECV ") != std::string::npos);
    // 滚动：小上限触发第二个文件
    const std::string dir2 = diag_tmp("pcap-rot");
    SipPcapWriter w2;
    PcapConfig c2;
    c2.dir = dir2;
    c2.max_file_mb = 1;
    CHECK(w2.open(c2));
    std::string big = reg;
    big += std::string(59000, 'A');
    for (int i = 0; i < 20; ++i) {
        CHECK(w2.write_sip(t0, true, "192.168.1.10", 5060, "192.168.1.20", 5060, big));
    }
    CHECK(w2.files_created() >= 2);
    CHECK(w2.current_path() != path);
    w.close();
    w2.close();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(dir2, ec);
}
