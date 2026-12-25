// SPDX-License-Identifier: GPL-3.0-or-later
// M6 测试：调试日志（分级/模块过滤、脱敏、按日文件与滚动、保留期清理、异常窗口保留、实时缓冲）与 SIP pcap 抓包。
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/time_util.h"
#include "diagnostics/diag_bundle.h"
#include "diagnostics/diag_log.h"
#include "diagnostics/sip_pcap.h"
#include "diagnostics/zip_writer.h"
#include "transcription/transcript_store.h"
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


namespace {

void put32(std::string* out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out->push_back(static_cast<char>((v >> (8 * i)) & 0xff));
}
void put16(std::string* out, uint16_t v) {
    out->push_back(static_cast<char>(v & 0xff));
    out->push_back(static_cast<char>((v >> 8) & 0xff));
}
// 构造与本模块一致的 pcap 字节（小端微秒）：pkts = {秒, 微秒}
std::string make_pcap(const std::vector<std::pair<uint32_t, uint32_t>>& pkts) {
    std::string out;
    put32(&out, 0xa1b2c3d4u);
    put16(&out, 2);
    put16(&out, 4);
    put32(&out, 0);
    put32(&out, 0);
    put32(&out, 65535);
    put32(&out, 1);
    for (const auto& p : pkts) {
        put32(&out, p.first);
        put32(&out, p.second);
        put32(&out, 8);
        put32(&out, 8);
        out.append("12345678");
    }
    return out;
}
void write_text(const std::string& path, const std::string& text) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream f(path, std::ios::binary);
    f << text;
}

}  // namespace

TEST(zip_writer_roundtrip) {
    const std::string dir = diag_tmp("zip");
    const std::string path = (std::filesystem::path(dir) / "bundle.zip").string();
    std::vector<ZipEntry> entries = {
        {"manifest.json", "{\"schema\":1}\n"},
        {"logs/中文日志.log", "line1\nline2\n"},
        {"empty.bin", ""},
    };
    std::string err;
    CHECK(write_zip_file(path, entries, &err));
    CHECK(err.empty());
    CHECK(std::filesystem::file_size(path) > 0);
    std::vector<ZipEntry> back;
    CHECK(read_zip_file(path, &back, &err));
    CHECK_EQ(back.size(), static_cast<size_t>(3));
    if (back.size() == 3) {
        CHECK_EQ(back[0].name, std::string("manifest.json"));
        CHECK_EQ(back[0].data, std::string("{\"schema\":1}\n"));
        CHECK_EQ(back[1].name, std::string("logs/中文日志.log"));
        CHECK_EQ(back[1].data, std::string("line1\nline2\n"));
        CHECK_EQ(back[2].name, std::string("empty.bin"));
        CHECK(back[2].data.empty());
    }
    // 空列表也可写出可读 zip
    std::vector<ZipEntry> none;
    std::vector<ZipEntry> back2;
    CHECK(write_zip_file(path, none, &err));
    CHECK(read_zip_file(path, &back2, &err));
    CHECK(back2.empty());
    // 不可写路径报错
    CHECK(!write_zip_file((std::filesystem::path(dir) / "no-such-dir" / "x.zip").string(), entries, &err));
    CHECK(!err.empty());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(diag_bundle_sanitize_and_mask) {
    Json s = Json::object();
    Json ai = Json::object();
    ai["api_key_ref"] = "keychain://ai.api_key";
    ai["api_key"] = "sk-secret";
    ai["endpoint"] = "wss://x/realtime";
    ai["note"] = "Authorization Bearer abc.def.ghi done";
    Json mail = Json::object();
    mail["pass_ref"] = "keychain://mail.smtp.pass";
    mail["password"] = "p@ss";
    mail["smtp_host"] = "smtp.example.com";
    Json tel = Json::object();
    tel["node_token_ref"] = "keychain://relay.node_token";
    tel["node_token"] = "tok";
    Json arr = Json::array();
    arr.push_back(Json("plain"));
    s["ai"] = ai;
    s["mail"] = mail;
    s["telemetry"] = tel;
    s["list"] = arr;
    s["secret"] = "top";
    const Json out = sanitize_settings_for_diag(s);
    CHECK(out.is_object());
    const Json* oai = out.find("ai");
    CHECK(oai && oai->is_object());
    if (oai && oai->is_object()) {
        CHECK(oai->find("api_key") == nullptr);
        CHECK(oai->find("api_key_ref") != nullptr);
        CHECK(oai->find("api_key_ref")->as_string() == "keychain://ai.api_key");
        const Json* note = oai->find("note");
        CHECK(note != nullptr);
        if (note) CHECK(note->as_string().find("abc.def.ghi") == std::string::npos);
        CHECK(oai->find("endpoint")->as_string() == "wss://x/realtime");
    }
    const Json* omail = out.find("mail");
    CHECK(omail && omail->find("password") == nullptr && omail->find("pass_ref") != nullptr);
    const Json* otel = out.find("telemetry");
    CHECK(otel && otel->find("node_token") == nullptr && otel->find("node_token_ref") != nullptr);
    CHECK(out.find("secret") == nullptr);
    CHECK(out.find("list") && out.find("list")->is_array() && out.find("list")->items()[0].as_string() == "plain");

    CHECK_EQ(mask_ip_for_sysinfo("192.168.1.25"), std::string("192.168.*.*"));
    CHECK_EQ(mask_ip_for_sysinfo("10.0.0.1"), std::string("10.0.*.*"));
    CHECK_EQ(mask_ip_for_sysinfo("127.0.0.1"), std::string("127.0.0.1"));
    CHECK_EQ(mask_ip_for_sysinfo("::1"), std::string("::1"));
    CHECK_EQ(mask_ip_for_sysinfo("2001:db8:85a3::8a2e:370:7334"), std::string("2001:db8::*"));
    CHECK_EQ(mask_ip_for_sysinfo(""), std::string(""));
    CHECK_EQ(mask_ip_for_sysinfo("bogus"), std::string("*"));
}

TEST(diag_bundle_pcap_window) {
    const std::string all = make_pcap({{1000, 0}, {2000, 500000}, {3000, 0}});
    int pkts = -1;
    const std::string filtered = pcap_filter_window(all, 1500000, 2500900, &pkts);
    CHECK_EQ(pkts, 1);
    CHECK_EQ(filtered.size(), static_cast<size_t>(24 + 16 + 8));
    CHECK_EQ(rd32(filtered, 24), 2000u);
    CHECK_EQ(rd32(filtered, 28), 500000u);
    int pkts_all = 0;
    const std::string kept = pcap_filter_window(all, 0, 0, &pkts_all);
    CHECK_EQ(pkts_all, 3);
    CHECK_EQ(kept.size(), all.size());
    int pkts_none = 0;
    const std::string zero = pcap_filter_window(all, 9000, 10000, &pkts_none);
    CHECK_EQ(pkts_none, 0);
    CHECK_EQ(zero.size(), static_cast<size_t>(24));
    int pkts_bad = 0;
    CHECK(pcap_filter_window("short", 0, 0, &pkts_bad).empty());
    // 非本格式 magic 不处理
    std::string big_endian = all;
    big_endian[0] = static_cast<char>(0xa1);
    big_endian[1] = static_cast<char>(0xb2);
    big_endian[2] = static_cast<char>(0xc3);
    big_endian[3] = static_cast<char>(0xd4);
    CHECK(pcap_filter_window(big_endian, 0, 0, &pkts_bad).empty());

    // diag 包名格式
    const std::string nm = diag_bundle_name(1766620000000LL);
    CHECK(nm.rfind("diag-", 0) == 0);
    CHECK(nm.size() == std::string("diag-YYYYMMDD-HHMMSS.zip").size());
    CHECK(nm.substr(nm.size() - 4) == ".zip");
}

TEST(diag_bundle_manual_and_single_call) {
    const std::string dir = diag_tmp("bundle");
    write_text((std::filesystem::path(dir) / "calldesk-20261225.log").string(), "line-a\n");
    write_text((std::filesystem::path(dir) / "ignored.log").string(), "skip\n");
    write_text((std::filesystem::path(dir) / "incidents" / "inc-20261225-100000" / "calldesk-20261225.log").string(),
               "incident\n");
    const std::string pcap_bytes = make_pcap({{1, 0}, {3, 0}, {5, 0}});
    write_text((std::filesystem::path(dir) / "pcap" / "sip-20261225-1045.pcap").string(), pcap_bytes);

    Json settings = Json::object();
    Json mail = Json::object();
    mail["password"] = "p@ss";
    mail["pass_ref"] = "keychain://mail.smtp.pass";
    settings["mail"] = mail;
    Json sysinfo = Json::object();
    sysinfo["os"] = "TestOS";

    const int64_t now = 1766620000000LL;
    BundleRequest req;
    req.reason = "manual";
    req.now_ms = now;
    req.diag_dir = dir;
    req.app_version = "1.0.0";
    req.build = "20261225";
    req.node_name = "坐席 8001";
    req.instance_id = "inst-1";
    req.sip_capture_on = true;
    req.debug_log_on = true;
    req.settings_snapshot = settings;
    req.sysinfo = sysinfo;
    req.recent_entries = {{now - 5000, LogLevel::Info, "app", "recent-in-memory"}};
    const BundleResult res = build_diag_bundle(req);
    CHECK(res.ok);
    CHECK(res.error.empty());
    CHECK_EQ(res.zip_name, diag_bundle_name(now));
    CHECK(std::filesystem::exists(res.path));
    CHECK(res.size_bytes > 0);
    CHECK_EQ(res.log_files, 1);
    CHECK(res.log_bytes == std::string("line-a\n").size());
    CHECK_EQ(res.incident_dirs, 1);
    CHECK_EQ(res.pcap_files, 1);
    CHECK_EQ(res.pcap_packets, 3);

    std::vector<ZipEntry> entries;
    std::string err;
    CHECK(read_zip_file(res.path, &entries, &err));
    auto find_entry = [&entries](const std::string& name) -> const ZipEntry* {
        for (const auto& e : entries)
            if (e.name == name) return &e;
        return nullptr;
    };
    const ZipEntry* manifest = find_entry("manifest.json");
    CHECK(manifest != nullptr);
    Json man;
    CHECK(manifest != nullptr && Json::parse(manifest->data, man));
    CHECK(man.is_object());
    if (man.is_object()) {
        CHECK(man.find("schema") && man.find("schema")->as_int() == 1);
        CHECK(man.find("reason") && man.find("reason")->as_string() == "manual");
        CHECK(man.find("single_call") && !man.find("single_call")->as_bool());
        CHECK(man.find("node_name") && man.find("node_name")->as_string() == "坐席 8001");
        CHECK(man.find("instance_id") && man.find("instance_id")->as_string() == "inst-1");
        const Json* sum = man.find("summary");
        CHECK(sum && sum->find("log_files") && sum->find("log_files")->as_int() == 1);
        CHECK(sum && sum->find("pcap_packets")->as_int() == 3);
        const Json* files = man.find("files");
        CHECK(files && files->is_array() && files->items().size() >= 6);
    }
    const ZipEntry* cfg = find_entry("config.json");
    CHECK(cfg != nullptr);
    if (cfg) {
        Json c;
        CHECK(Json::parse(cfg->data, c));
        CHECK(c.is_object());
        if (c.is_object()) {
            const Json* m = c.find("mail");
            CHECK(m && m->is_object());
            if (m && m->is_object()) {
                CHECK(m->find("password") == nullptr);
                CHECK(m->find("pass_ref") != nullptr);
            }
        }
    }
    const ZipEntry* si = find_entry("sysinfo.json");
    CHECK(si != nullptr);
    if (si) {
        Json j;
        CHECK(Json::parse(si->data, j));
        CHECK(j.is_object() && j.find("app_version") && j.find("app_version")->as_string() == "1.0.0");
        CHECK(j.find("os") && j.find("os")->as_string() == "TestOS");
    }
    CHECK(find_entry("logs/calldesk-20261225.log") != nullptr);
    CHECK(find_entry("logs/ignored.log") == nullptr);
    CHECK(find_entry("logs/debug.log") == nullptr);  // 磁盘日志存在时不回退内存缓冲
    CHECK(find_entry("incidents/inc-20261225-100000/calldesk-20261225.log") != nullptr);
    CHECK(find_entry("pcap/sip-20261225-1045.pcap") != nullptr);

    // 同一秒再次导出：追加 -2 后缀
    const BundleResult res2 = build_diag_bundle(req);
    CHECK(res2.ok);
    CHECK(res2.zip_name != res.zip_name);
    CHECK(res2.zip_name.find("-2.zip") != std::string::npos);

    // ---- 单通导出：时间窗裁剪日志 / AI 事件 / 转写 / pcap ----
    BundleRequest call;
    call.reason = "call";
    call.single_call = true;
    call.now_ms = now;
    call.diag_dir = dir;
    call.app_version = "1.0.0";
    call.from_ms = 1500;
    call.to_ms = 3500;
    call.call_id = "sip-call-1";
    call.record_id = "c-0001";
    call.number = "13800138000";
    call.transcript_text = "1\n00:00:00,000 --> 00:00:02,000\nAI：您好\n";
    call.transcript_segments = 1;
    call.settings_snapshot = settings;
    call.sysinfo = sysinfo;
    call.recent_entries = {
        {1000, LogLevel::Info, "sip", "REGISTER out-of-window"},
        {2000, LogLevel::Info, "sip", "INVITE in-window"},
        {2500, LogLevel::Info, "ai", "ws send 12 bytes"},
        {3000, LogLevel::Warn, "asr", "partial transcript"},
        {4000, LogLevel::Info, "sip", "BYE out-of-window"},
    };
    const BundleResult cres = build_diag_bundle(call);
    CHECK(cres.ok);
    CHECK_EQ(cres.log_files, 1);
    CHECK_EQ(cres.ai_events, 2);
    CHECK_EQ(cres.pcap_files, 1);
    CHECK_EQ(cres.pcap_packets, 1);
    std::vector<ZipEntry> cent;
    CHECK(read_zip_file(cres.path, &cent, &err));
    auto cfind = [&cent](const std::string& name) -> const ZipEntry* {
        for (const auto& e : cent)
            if (e.name == name) return &e;
        return nullptr;
    };
    const ZipEntry* clog = cfind("logs/call.log");
    CHECK(clog != nullptr);
    if (clog) {
        CHECK(clog->data.find("INVITE in-window") != std::string::npos);
        CHECK(clog->data.find("ws send 12 bytes") != std::string::npos);
        CHECK(clog->data.find("out-of-window") == std::string::npos);
    }
    const ZipEntry* cai = cfind("ai/ws_events.log");
    CHECK(cai != nullptr);
    if (cai) {
        CHECK(cai->data.find("ws send 12 bytes") != std::string::npos);
        CHECK(cai->data.find("partial transcript") != std::string::npos);
        CHECK(cai->data.find("INVITE") == std::string::npos);
    }
    const ZipEntry* ctr = cfind("transcript.txt");
    CHECK(ctr != nullptr && ctr->data == call.transcript_text);
    const ZipEntry* cpcap = cfind("pcap/sip-20261225-1045.pcap");
    CHECK(cpcap != nullptr);
    if (cpcap) {
        CHECK_EQ(cpcap->data.size(), static_cast<size_t>(24 + 16 + 8));
        CHECK_EQ(rd32(cpcap->data, 24), 3u);
    }
    const ZipEntry* cman = cfind("manifest.json");
    CHECK(cman != nullptr);
    if (cman) {
        Json m;
        CHECK(Json::parse(cman->data, m));
        CHECK(m.is_object());
        if (m.is_object()) {
            CHECK(m.find("single_call") && m.find("single_call")->as_bool());
            CHECK(m.find("call_id") && m.find("call_id")->as_string() == "sip-call-1");
            CHECK(m.find("record_id") && m.find("record_id")->as_string() == "c-0001");
            CHECK(m.find("transcript_segments") && m.find("transcript_segments")->as_int() == 1);
            const Json* w = m.find("window");
            CHECK(w && w->is_object() && w->find("from") && w->find("to"));
            const Json* sum = m.find("summary");
            CHECK(sum && sum->find("ai_events")->as_int() == 2);
        }
    }
    // 单通：无磁盘日志/时间窗无命中时 logs/call.log 仍存在（可能为空）
    BundleRequest none = call;
    none.from_ms = 9000;
    none.to_ms = 9500;
    none.recent_entries.clear();
    none.max_pcap_bytes = 1;  // 预算极小：不纳入 pcap
    const BundleResult nres = build_diag_bundle(none);
    CHECK(nres.ok);
    CHECK_EQ(nres.pcap_files, 0);
    CHECK_EQ(nres.ai_events, 0);
    std::vector<ZipEntry> nent;
    CHECK(read_zip_file(nres.path, &nent, &err));
    bool has_empty_call_log = false;
    for (const auto& e : nent) {
        if (e.name == "logs/call.log" && e.data.empty()) has_empty_call_log = true;
    }
    CHECK(has_empty_call_log);

    // 空目录字段校验
    BundleRequest bad;
    bad.diag_dir = "";
    const BundleResult bres = build_diag_bundle(bad);
    CHECK(!bres.ok);
    CHECK(!bres.error.empty());

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(transcript_export_txt_and_srt) {
    CHECK_EQ(srt_timestamp(0.0), std::string("00:00:00,000"));
    CHECK_EQ(srt_timestamp(3661.5), std::string("01:01:01,500"));
    CHECK_EQ(srt_timestamp(-3.0), std::string("00:00:00,000"));
    CHECK_EQ(srt_timestamp(59.9996), std::string("00:01:00,000"));

    Transcript tr;
    tr.segments.push_back({0.0, "ai", "您好，请出示身份证310101199001011234"});
    tr.segments.push_back({1.25, "customer", "我的邮箱 a@b.com，也可以看 https://example.com/help"});
    tr.segments.push_back({2.5, "agent", "已为您登记"});

    const std::string txt = format_transcript_txt(tr, "通话记录 c-1 转写", false);
    CHECK(txt.find("通话记录 c-1 转写") == 0);
    CHECK(txt.find("[00:00] AI：您好，请出示身份证310101199001011234") != std::string::npos);
    CHECK(txt.find("[00:01] 客户：我的邮箱 a@b.com，也可以看 https://example.com/help") != std::string::npos);
    CHECK(txt.find("[00:02] 人工：已为您登记") != std::string::npos);
    const std::string masked = format_transcript_txt(tr, "T", true);
    CHECK(masked.find("310101199001011234") == std::string::npos);
    CHECK(masked.find("3101**********1234") != std::string::npos);
    CHECK(masked.find("a@b.com") == std::string::npos);
    CHECK(masked.find("[邮箱]") != std::string::npos);
    CHECK(masked.find("https://example.com/help") == std::string::npos);
    CHECK(masked.find("[链接]") != std::string::npos);
    CHECK(masked.find("，也可以看") != std::string::npos);

    const std::string srt = format_transcript_srt(tr, false);
    CHECK(srt.rfind("1\n00:00:00,000 --> 00:00:01,250\nAI：您好，请出示身份证310101199001011234\n\n", 0) == 0);
    CHECK(srt.find("2\n00:00:01,250 --> 00:00:02,500\n客户：我的邮箱 a@b.com，也可以看 https://example.com/help\n\n") != std::string::npos);
    CHECK(srt.find("3\n00:00:02,500 --> 00:00:05,000\n人工：已为您登记\n\n") != std::string::npos);
    const std::string srt_masked = format_transcript_srt(tr, true);
    CHECK(srt_masked.find("310101199001011234") == std::string::npos);
    CHECK(srt_masked.find("a@b.com") == std::string::npos);
    CHECK(srt_masked.find("example.com/help") == std::string::npos);
    CHECK(srt_masked.find("AI：您好") != std::string::npos);
    // 无脱敏开关关闭时原样输出
    Transcript plain;
    plain.segments.push_back({0.0, "customer", "邮箱 x@y.cn"});
    CHECK_EQ(format_transcript_srt(plain, false).find("x@y.cn") != std::string::npos, true);
    CHECK_EQ(format_transcript_txt(plain, "T", false).find("x@y.cn") != std::string::npos, true);

    Transcript empty;
    CHECK(format_transcript_srt(empty, false).empty());
    CHECK_EQ(format_transcript_txt(empty, "标题", false), std::string("标题\n\n"));
}
