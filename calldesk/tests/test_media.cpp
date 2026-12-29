// SPDX-License-Identifier: GPL-3.0-or-later
// M3 测试：WAV 写入/修复、录音管线（命名/暂停/原子重命名/崩溃恢复）、转写存储、录音库与留存回收站
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "core/crypto.h"
#include "core/format.h"
#include "core/time_util.h"
#include "media/recording_manager.h"
#include "media/wav_writer.h"
#include "records/call_record_repository.h"
#include "records/recording_repository.h"
#include "storage/database.h"
#include "transcription/transcript_store.h"

#include "test_harness.h"

using namespace calldesk;
namespace fs = std::filesystem;

namespace {

std::string temp_dir(const std::string& tag) {
    const fs::path p = fs::temp_directory_path() / ("calldesk_test_" + tag + "_" + uuid_v4());
    fs::create_directories(p);
    return p.string();
}

uint32_t read_u32(const std::string& bytes, size_t off) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(bytes.data() + off);
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// 写入一条通话记录（供录音/转写关联查询）
struct DbFixture {
    Database db;
    std::unique_ptr<CallRecordRepository> calls;
    std::unique_ptr<TranscriptStore> transcripts;
    std::unique_ptr<RecordingRepository> recordings;

    DbFixture() {
        std::string err;
        db.open(":memory:");
        db.migrate(&err);
        calls = std::make_unique<CallRecordRepository>(db);
        transcripts = std::make_unique<TranscriptStore>(db);
        recordings = std::make_unique<RecordingRepository>(db);
    }

    void add_call(const std::string& id, const std::string& dir, const std::string& number,
                  int64_t started, const std::string& contact_id = "", bool ai = false,
                  const std::string& caller_kind = "room_number") {
        CallRecord r;
        r.id = id;
        r.call_id = "sip-" + id;
        r.direction = dir;
        r.number = number;
        r.number_masked = mask_phone(number);
        r.result = "answered";
        r.duration_sec = 60;
        r.started_at = started;
        r.ended_at = started + 60000;
        r.account_id = "acc_1";
        r.agent_ext = "8001";
        r.ai_involved = ai;
        r.contact_id = contact_id;
        r.created_at = started;
        r.attempt_key = "att-" + id;
        r.caller_kind = caller_kind;
        r.called = number;
        r.outcome = "completed";
        CHECK(calls->insert(r));
    }
    void add_contact(const std::string& id, const std::string& name, const std::string& number) {
        CHECK(db.exec("INSERT INTO contacts(id, name, number) VALUES(?,?,?);",
                      {SqlValue::text(id), SqlValue::text(name), SqlValue::text(number)}));
    }
};

}  // namespace

TEST(wav_writer_roundtrip_and_header) {
    const std::string dir = temp_dir("wav");
    const std::string path = (fs::path(dir) / "a.wav").string();
    media::WavWriter w;
    std::string err;
    CHECK(w.open(path, media::WavInfo{16000, 2, 16}, &err));
    std::vector<int16_t> left(1000, 100), right(1000, -100);
    std::vector<int16_t> inter;
    media::interleave_stereo(left.data(), right.data(), 1000, 2, inter);
    CHECK_EQ(inter.size(), static_cast<size_t>(2000));
    CHECK_EQ(inter[0], static_cast<int16_t>(100));
    CHECK_EQ(inter[1], static_cast<int16_t>(-100));
    CHECK(w.append_pcm16(inter.data(), 1000, &err));
    CHECK(w.append_silence(500, &err));
    CHECK_EQ(w.frames_written(), static_cast<size_t>(1500));
    CHECK_EQ(w.data_bytes(), static_cast<uint64_t>(1500 * 4));
    CHECK(w.finalize(&err));
    CHECK(!w.is_open());

    const std::string bytes = read_file(path);
    CHECK_EQ(bytes.size(), static_cast<size_t>(44 + 6000));
    CHECK_EQ(bytes.compare(0, 4, "RIFF"), 0);
    CHECK_EQ(read_u32(bytes, 4), static_cast<uint32_t>(36 + 6000));
    CHECK_EQ(read_u32(bytes, 24), static_cast<uint32_t>(16000));
    CHECK_EQ(read_u32(bytes, 40), static_cast<uint32_t>(6000));

    media::WavInfo info;
    uint64_t data = 0;
    CHECK(media::WavWriter::read_header(path, &info, &data));
    CHECK_EQ(info.sample_rate, 16000);
    CHECK_EQ(info.channels, 2);
    CHECK_EQ(data, static_cast<uint64_t>(6000));
    fs::remove_all(dir);
}

TEST(wav_writer_repair_after_crash) {
    const std::string dir = temp_dir("wavrepair");
    const std::string path = (fs::path(dir) / "b.wav.part").string();
    media::WavWriter w;
    std::string err;
    CHECK(w.open(path, media::WavInfo{16000, 2, 16}, &err));
    std::vector<int16_t> pcm(600, 7);
    CHECK(w.append_pcm16(pcm.data(), 300, &err));
    w.abort();  // 模拟崩溃：不写长度
    {
        const std::string bytes = read_file(path);
        CHECK_EQ(bytes.size(), static_cast<size_t>(44 + 1200));
        CHECK_EQ(read_u32(bytes, 40), static_cast<uint32_t>(0));
    }
    // 末尾多出 3 个不完整字节（非整帧）
    {
        std::ofstream app(path, std::ios::binary | std::ios::app);
        app.write("xyz", 3);
    }
    uint64_t fixed = 0;
    CHECK(media::WavWriter::repair_header(path, &fixed, &err));
    CHECK_EQ(fixed, static_cast<uint64_t>(1200));
    media::WavInfo info;
    uint64_t data = 0;
    CHECK(media::WavWriter::read_header(path, &info, &data));
    CHECK_EQ(data, static_cast<uint64_t>(1200));
    CHECK_EQ(fs::file_size(path), static_cast<uint64_t>(44 + 1200));
    // 非 WAV 文件修复失败
    const std::string bad = (fs::path(dir) / "bad.bin").string();
    {
        std::ofstream o(bad, std::ios::binary);
        o << "not a wav";
    }
    CHECK(!media::WavWriter::repair_header(bad, nullptr, &err));
    fs::remove_all(dir);
}

TEST(recording_manager_naming_pause_stop_recover) {
    const std::string dir = temp_dir("rec");
    media::RecordingConfig cfg;
    cfg.dir = dir;
    cfg.sample_rate = 16000;
    cfg.channels = 2;
    FakeClock clock;
    const int64_t now = clock.now_ms();
    media::RecordingManager mgr(cfg);
    std::string err;

    const std::string id1 = mgr.start("call-1", "rec-row-1", now, &err);
    CHECK_EQ(id1, "rec-" + date_compact(now, true) + "-" + hhmm(now, true) + "-01");
    CHECK(mgr.is_recording("call-1"));
    CHECK(mgr.active("call-1") != nullptr);
    CHECK(mgr.active("call-1")->part_path.find(".wav.part") != std::string::npos);
    CHECK(mgr.active("call-1")->final_path.find("/" + date_compact(now, true).substr(0, 4) + "/") !=
          std::string::npos);
    // 同一通话重复 start 返回已有编号
    CHECK_EQ(mgr.start("call-1", "rec-row-1", now, &err), id1);

    std::vector<int16_t> left(1600, 1000), right(1600, -1000);
    CHECK(mgr.append("call-1", left.data(), right.data(), 1600, &err));
    CHECK(mgr.set_paused("call-1", true));
    CHECK(mgr.is_paused("call-1"));
    // 暂停期间仍写入等长静音，时间轴保持连续
    CHECK(mgr.append("call-1", left.data(), right.data(), 800, &err));
    CHECK(mgr.set_paused("call-1", false));
    CHECK(mgr.append("call-1", left.data(), right.data(), 1600, &err));
    CHECK_EQ(mgr.active("call-1")->frames, static_cast<size_t>(4000));

    media::FinishedRecording fin;
    CHECK(mgr.stop("call-1", now + 4000, &fin, &err));
    CHECK(!mgr.is_recording("call-1"));
    CHECK_EQ(fin.recording_id, id1);
    CHECK_EQ(fin.file_name, id1 + ".wav");
    CHECK(fs::exists(fin.file_path));
    CHECK(!fs::exists(fin.file_path + ".part"));
    CHECK_EQ(fin.size_bytes, static_cast<uint64_t>(44 + 4000 * 4));
    CHECK_EQ(fin.duration_sec, 0);  // 4000 帧 = 0.25 s → 四舍五入 0
    CHECK_EQ(fin.channels, 2);
    CHECK_EQ(fin.sample_rate, 16000);
    // 校验暂停段为静音（第 1600 帧之后为 0）
    {
        const std::string bytes = read_file(fin.file_path);
        CHECK_EQ(bytes.size(), static_cast<size_t>(44 + 16000));
        const unsigned char* p = reinterpret_cast<const unsigned char*>(bytes.data() + 44);
        const size_t paused_off = 1600 * 4;
        bool all_zero = true;
        for (size_t i = 0; i < 800 * 4; ++i) all_zero = all_zero && p[paused_off + i] == 0;
        CHECK(all_zero);
        // unpause 后恢复为 L=1000, R=-1000
        const int16_t l = static_cast<int16_t>(p[2400 * 4] | (p[2400 * 4 + 1] << 8));
        CHECK_EQ(l, static_cast<int16_t>(1000));
    }

    // 同日第二段 → -02
    const std::string id2 = mgr.start("call-2", "rec-row-2", now + 5000, &err);
    CHECK_EQ(id2, "rec-" + date_compact(now, true) + "-" + hhmm(now, true) + "-02");
    CHECK(mgr.append("call-2", left.data(), right.data(), 800, &err));
    CHECK(mgr.append("call-2", left.data(), right.data(), 800, &err));
    // 模拟崩溃：不 stop，直接剩下 .part
    CHECK(mgr.active("call-2") != nullptr);
    const std::string part_path = mgr.active("call-2")->part_path;
    mgr.abort("call-2");
    CHECK(fs::exists(part_path));

    // 新进程启动恢复
    media::RecordingManager mgr2(cfg);
    err.clear();
    const auto rec = mgr2.recover_partials(&err);
    CHECK_EQ(rec.size(), static_cast<size_t>(1));
    if (!rec.empty()) {
        CHECK_EQ(rec[0].recording_id, id2);
        CHECK(fs::exists(rec[0].file_path));
        CHECK(!fs::exists(part_path));
        CHECK_EQ(rec[0].size_bytes, static_cast<uint64_t>(44 + 1600 * 4));
        CHECK_EQ(rec[0].duration_sec, 0);
    }
    CHECK_EQ(mgr2.count_in_month(now), 2);
    CHECK(mgr2.dir_size_bytes() > 0);
    // 无法创建（空目录）时返回错误
    media::RecordingConfig bad_cfg;
    bad_cfg.dir = "";
    media::RecordingManager bad(bad_cfg);
    err.clear();
    CHECK(bad.start("x", "y", now, &err).empty());
    CHECK(!err.empty());
    fs::remove_all(dir);
}

TEST(recording_manager_mp3_format) {
    const std::string dir = temp_dir("recmp3");
    media::RecordingConfig cfg;
    cfg.dir = dir;
    cfg.sample_rate = 16000;
    cfg.channels = 2;
    cfg.format = media::RecordingFormat::kMp3;
    cfg.mp3_bitrate_kbps = 64;
    const int64_t now = 1766628000000LL;
    media::RecordingManager mgr(cfg);
    std::string err;

    const std::string id = mgr.start("call-mp3", "rec-row-mp3", now, &err);
    CHECK(!id.empty());
    CHECK(mgr.active("call-mp3") != nullptr);
    CHECK(mgr.active("call-mp3")->part_path.find(".mp3.part") != std::string::npos);
    CHECK(mgr.active("call-mp3")->format == media::RecordingFormat::kMp3);

    // 写入约 0.1s 音频（1600 帧 = 0.1s @ 16kHz）
    std::vector<int16_t> left(1600, 1000), right(1600, -1000);
    CHECK(mgr.append("call-mp3", left.data(), right.data(), 1600, &err));
    CHECK(mgr.append("call-mp3", left.data(), right.data(), 1600, &err));

    media::FinishedRecording fin;
    CHECK(mgr.stop("call-mp3", now + 200, &fin, &err));
    CHECK_EQ(fin.format, std::string("mp3"));
    CHECK_EQ(fin.file_name, id + ".mp3");
    CHECK(fs::exists(fin.file_path));
    CHECK(!fs::exists(fin.file_path + ".part"));
    CHECK(fin.data_bytes > 0);
    CHECK_EQ(fin.size_bytes, fin.data_bytes);  // MP3 无固定头，size == data
    // MP3 文件头应为 ID3 或帧同步字；验证至少是合法容器（前两字节非空且文件可读）
    {
        std::ifstream in(fin.file_path, std::ios::binary);
        CHECK(in.is_open());
        char hdr[2] = {0, 0};
        in.read(hdr, 2);
        CHECK(in.gcount() == 2);
    }
    // MP3 崩溃恢复：.mp3.part 直接按文件大小恢复
    const std::string id2 = mgr.start("call-mp3-2", "rec-row-mp3-2", now + 5000, &err);
    CHECK(mgr.append("call-mp3-2", left.data(), right.data(), 800, &err));
    const std::string part2 = mgr.active("call-mp3-2")->part_path;
    mgr.abort("call-mp3-2");
    CHECK(fs::exists(part2));

    media::RecordingManager mgr2(cfg);
    err.clear();
    const auto rec = mgr2.recover_partials(&err);
    CHECK_EQ(rec.size(), static_cast<size_t>(1));
    if (!rec.empty()) {
        CHECK_EQ(rec[0].recording_id, id2);
        CHECK(fs::exists(rec[0].file_path));
        CHECK(rec[0].size_bytes > 0);
    }
    fs::remove_all(dir);
}

TEST(transcript_store_roundtrip_search_and_mask) {
    DbFixture f;
    const int64_t now = 1766628000000LL;
    f.add_call("c1", "in", "13800135621", now, "ct1");
    f.add_contact("ct1", "陈昱", "13800135621");

    Transcript t;
    t.recording_id = "rec-20261225-1042-01";
    t.call_record_id = "c1";
    t.source = "ai_ws";
    t.updated_at = now;
    t.segments = {
        {0.5, "ai", "您好，这里是云栖客服中心，请问有什么可以帮您？"},
        {4.2, "customer", "我房间卫生间漏水，楼上也漏水。"},
        {9.8, "agent", "好的，我马上安排工程部上门处理漏水问题。"},
    };
    t.summary.intent = "客房维修";
    t.summary.sentiment = "中性";
    t.summary.sentiment_end = "满意";
    t.summary.key_points = {"卫生间漏水", "房号 1208"};
    t.summary.follow_ups = {"工程部 30 分钟内上门"};
    t.summary.work_orders = {"WO-20261225-01"};
    std::string err;
    CHECK(f.transcripts->save(t, &err));
    CHECK(f.transcripts->exists(t.recording_id));

    Transcript out;
    CHECK(f.transcripts->load(t.recording_id, out));
    CHECK_EQ(out.segments.size(), static_cast<size_t>(3));
    CHECK_EQ(out.segments[1].speaker, std::string("customer"));
    CHECK_EQ(out.speaker_count, 3);
    CHECK_EQ(out.summary.intent, std::string("客房维修"));
    CHECK_EQ(out.summary.key_points.size(), static_cast<size_t>(2));
    CHECK_EQ(out.summary.work_orders.size(), static_cast<size_t>(1));
    CHECK_EQ(out.source, std::string("ai_ws"));
    // 通话记录转写状态同步为 done
    CallRecord rec;
    CHECK(f.calls->get("c1", rec));
    CHECK_EQ(rec.transcript_status, std::string("done"));

    CHECK_EQ(count_keyword_hits("卫生间漏水，楼上也漏水", "漏水"), 2);
    CHECK_EQ(count_keyword_hits("Hello hello HELLO", "hello"), 3);
    CHECK_EQ(count_keyword_hits("无匹配", "漏水"), 0);
    std::vector<std::string> found = f.transcripts->search_recordings("漏水");
    CHECK_EQ(found.size(), static_cast<size_t>(1));
    if (!found.empty()) CHECK_EQ(found[0], t.recording_id);
    CHECK(f.transcripts->search_recordings("100%不存在").empty());
    // 摘要字段也可命中
    CHECK_EQ(f.transcripts->search_recordings("工程部").size(), static_cast<size_t>(1));
    // 状态可单独更新
    CHECK(f.transcripts->set_status("c1", "failed"));
    CHECK(f.calls->get("c1", rec));
    CHECK_EQ(rec.transcript_status, std::string("failed"));
    // 展示层脱敏（原文保留在库中）
    const std::string raw = "身份证 310101199001011234 与卡号 6222021234567890123";
    const std::string masked = mask_transcript_text(raw, true);
    CHECK(masked.find("310101199001011234") == std::string::npos);
    CHECK(masked.find("6222021234567890123") == std::string::npos);
    CHECK(masked.find("3101**********1234") != std::string::npos);
    CHECK_EQ(mask_transcript_text(raw, false), raw);
    // 标签
    CHECK_EQ(speaker_label("ai"), std::string("AI"));
    CHECK_EQ(speaker_label("customer"), std::string("客户"));
    CHECK_EQ(speaker_label("agent"), std::string("人工"));
    // 保留期
    CHECK_EQ(retention_deadline(now, 180), now + 180LL * 86400000LL);
    CHECK_EQ(retention_deadline(now, 0), 0);
    CHECK(f.transcripts->remove(t.recording_id));
    CHECK(!f.transcripts->exists(t.recording_id));
}

TEST(recording_repository_query_stats_and_retention) {
    DbFixture f;
    const FakeClock clock;
    const int64_t now = clock.now_ms();
    const int64_t hour = 3600LL * 1000;
    f.add_contact("ct1", "陈昱", "13800135621");
    f.add_call("c1", "in", "13800135621", now - hour, "ct1", true);
    f.add_call("c2", "out", "13900139000", now - 2 * hour, "", false);
    f.add_call("c3", "in", "8001", now - 3 * hour, "", false, "extension");

    auto make = [&](const std::string& id, const std::string& call_rec, const std::string& name,
                    int64_t started, int64_t retention, uint64_t bytes) {
        media::FinishedRecording r;
        r.recording_id = id;
        r.call_record_id = call_rec;
        r.file_name = name;
        r.file_path = "/nonexistent/" + name;  // 仅测库；文件操作测试另建真实文件
        r.size_bytes = bytes;
        r.duration_sec = 60;
        r.sample_rate = 16000;
        r.channels = 2;
        std::string err;
        CHECK(f.recordings->insert(r, retention, started, &err));
    };
    make("rec-01", "c1", "rec-01.wav", now - hour, now - 1000, 1000);       // 已到期
    make("rec-02", "c2", "rec-02.wav", now - 2 * hour, now + 10 * 86400000LL, 2000);
    make("rec-03", "c3", "rec-03.wav", now - 3 * hour, 0, 3000);              // 永久保留

    CHECK_EQ(f.recordings->count(RecordingQuery{}), 3);
    RecordingQuery q;
    q.search = "陈昱";
    CHECK_EQ(f.recordings->count(q), 1);
    q.search = "13900139000";
    CHECK_EQ(f.recordings->count(q), 1);
    q.search = "13800135621";
    const auto by_number = f.recordings->list(q);
    CHECK_EQ(by_number.size(), static_cast<size_t>(1));
    if (!by_number.empty()) {
        CHECK_EQ(by_number[0].id, std::string("rec-01"));
        CHECK_EQ(by_number[0].contact_name, std::string("陈昱"));
        CHECK(by_number[0].ai_involved);
        CHECK_EQ(by_number[0].started_at, now - hour);
    }
    // 转写全文关键词命中（转写写入 rec-02 对应通话 c2）
    Transcript t;
    t.recording_id = "rec-02";
    t.call_record_id = "c2";
    t.segments = {{1.0, "customer", "房间漏水了"}};
    CHECK(f.transcripts->save(t));
    q = RecordingQuery{};
    q.search = "漏水";
    CHECK_EQ(f.recordings->count(q), 1);
    {
        const auto hit = f.recordings->list(q);
        CHECK_EQ(hit.size(), static_cast<size_t>(1));
        if (!hit.empty()) CHECK_EQ(hit[0].id, std::string("rec-02"));
    }
    // 方向 / AI / 转写状态筛选
    q = RecordingQuery{};
    q.direction = "out";
    CHECK_EQ(f.recordings->count(q), 1);
    q = RecordingQuery{};
    q.ai_filter = 1;
    CHECK_EQ(f.recordings->count(q), 1);
    q = RecordingQuery{};
    q.transcript = "done";
    CHECK_EQ(f.recordings->count(q), 1);
    q.transcript = "pending";
    CHECK_EQ(f.recordings->count(q), 2);
    // 分页
    q = RecordingQuery{};
    q.limit = 2;
    q.offset = 0;
    CHECK_EQ(f.recordings->list(q).size(), static_cast<size_t>(2));
    q.offset = 2;
    CHECK_EQ(f.recordings->list(q).size(), static_cast<size_t>(1));

    // 汇总统计：应转写 = 非内线的录音数（rec-01、rec-02），已转写 1
    const RecordingStats st = f.recordings->stats(now, 180, 6000);
    CHECK_EQ(st.month_count, 3);
    CHECK_EQ(st.transcript_due, 2);
    CHECK_EQ(st.transcript_done, 1);
    CHECK_EQ(st.transcript_done_percent, 50);
    CHECK_EQ(st.storage_bytes, static_cast<uint64_t>(6000));
    CHECK_EQ(st.retention_days, 180);

    // 留存在真实目录上的移动/恢复/清除
    const std::string dir = temp_dir("recrepo");
    const std::string trash = RecordingRepository::default_trash_dir(dir);
    CHECK_EQ(trash, (fs::path(dir) / ".trash").string());
    DbFixture g;
    g.add_call("g1", "in", "13800135621", now - hour);
    g.add_call("g2", "out", "13900139000", now - hour);
    auto write_rec = [&](const std::string& id, const std::string& call_rec, const std::string& name,
                         int64_t retention) {
        const fs::path p = fs::path(dir) / name;
        std::ofstream o(p, std::ios::binary);
        o << "RIFFDATA" << id;
        o.close();
        media::FinishedRecording r;
        r.recording_id = id;
        r.call_record_id = call_rec;
        r.file_name = name;
        r.file_path = p.string();
        r.size_bytes = fs::file_size(p);
        r.duration_sec = 5;
        CHECK(g.recordings->insert(r, retention, now - hour));
        return p.string();
    };
    const std::string p1 = write_rec("r-exp", "g1", "r-exp.wav", now - 1000);
    const std::string p2 = write_rec("r-keep", "g2", "r-keep.wav", 0);

    const RetentionReport rep = g.recordings->run_retention(now, trash, 7);
    CHECK_EQ(rep.moved_to_trash.size(), static_cast<size_t>(1));
    CHECK_EQ(rep.moved_to_trash[0], std::string("r-exp"));
    CHECK_EQ(rep.failed, 0);
    CHECK(!fs::exists(p1));
    CHECK(fs::exists(fs::path(trash) / "r-exp.wav"));
    RecordingRow row;
    CHECK(g.recordings->get("r-exp", row));
    CHECK(row.deleted_at > 0);
    RecordingQuery only_trash;
    only_trash.trash_only = true;
    CHECK_EQ(g.recordings->count(only_trash), 1);
    CHECK_EQ(g.recordings->count(RecordingQuery{}), 1);

    // 7 天内可恢复
    CHECK(g.recordings->restore_from_trash("r-exp", trash));
    CHECK(fs::exists(p1));
    CHECK(!fs::exists(fs::path(trash) / "r-exp.wav"));
    CHECK(g.recordings->get("r-exp", row));
    CHECK_EQ(row.deleted_at, 0);

    // 再次到期 → 回收站；超过 7 天 → 物理删除
    CHECK_EQ(g.recordings->run_retention(now, trash, 7).moved_to_trash.size(), static_cast<size_t>(1));
    CHECK(fs::exists(fs::path(trash) / "r-exp.wav"));
    const int64_t later = now + 8LL * 86400000LL;
    const RetentionReport rep2 = g.recordings->run_retention(later, trash, 7);
    CHECK_EQ(rep2.purged.size(), static_cast<size_t>(1));
    CHECK(!fs::exists(fs::path(trash) / "r-exp.wav"));
    CHECK(!g.recordings->get("r-exp", row));
    // 永久保留的不受影响
    CHECK(fs::exists(p2));
    CHECK(g.recordings->get("r-keep", row));
    // 立即清除
    CHECK(g.recordings->purge_now("r-keep", trash));
    CHECK(!fs::exists(p2));
    CHECK(!g.recordings->get("r-keep", row));
    fs::remove_all(dir);
}
