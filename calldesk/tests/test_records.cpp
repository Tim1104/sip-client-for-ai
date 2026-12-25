// SPDX-License-Identifier: GPL-3.0-or-later
// M2 测试：通话记录仓库（CRUD/筛选/搜索/分页/今日统计/CSV 防注入/崩溃恢复）与结果映射
#include <memory>
#include <string>

#include "core/call_types.h"
#include "core/format.h"
#include "core/time_util.h"
#include "records/call_record_repository.h"
#include "storage/database.h"

#include "test_harness.h"

using namespace calldesk;

namespace {

struct RecordFixture {
    Database db;
    std::unique_ptr<CallRecordRepository> repo;

    RecordFixture() {
        std::string err;
        db.open(":memory:");
        db.migrate(&err);
        repo = std::make_unique<CallRecordRepository>(db);
    }

    void add(const std::string& id, const std::string& dir, const std::string& number,
             const std::string& result, int dur, int64_t started, bool ai = false,
             const std::string& contact_id = "") {
        CallRecord r;
        r.id = id;
        r.call_id = "sip-" + id;
        r.direction = dir;
        r.number = number;
        r.number_masked = mask_phone(number);
        r.result = result;
        r.duration_sec = dur;
        r.started_at = started;
        r.ended_at = dur > 0 ? started + dur * 1000LL : started;
        r.account_id = "acc_1";
        r.agent_ext = "8001";
        r.ai_involved = ai;
        r.contact_id = contact_id;
        r.created_at = started;
        r.attempt_key = "att-" + id;
        r.caller_kind = dir == "in" ? "room_number" : "extension";
        r.called = number;
        r.outcome = "completed";
        r.end_reason = "caller_hangup";
        r.sip_final_status = 200;
        r.backend_connect_ms = 320;
        r.first_audio_ms = 540;
        r.user_turns = 2;
        r.ai_responses = 2;
        r.interruptions = 1;
        r.tool_calls_json = "{\"transfer_to_human\":1}";
        r.transfer_requested = true;
        r.transfer_trigger = "tool_call";
        r.transfer_result = "success";
        r.transfer_attempts = 1;
        r.transfer_method = "refer";
        r.codec = "PCMA";
        r.rx_packets = 100;
        r.tx_packets = 110;
        r.rx_lost = 2;
        r.jitter_ms = 12.5;
        r.summary_json = "{\"text\":\"ok\"}";
        std::string err;
        CHECK(repo->insert(r, &err));
    }
};

}  // namespace

TEST(records_insert_get_update_roundtrip) {
    RecordFixture f;
    f.add("c-1", "in", "13800138000", "ai_done", 65, 1766628000000LL, true);
    CallRecord got;
    CHECK(f.repo->get("c-1", got));
    CHECK_EQ(got.id, std::string("c-1"));
    CHECK_EQ(got.call_id, std::string("sip-c-1"));
    CHECK_EQ(got.direction, std::string("in"));
    CHECK_EQ(got.number, std::string("13800138000"));
    CHECK_EQ(got.number_masked, std::string("138****8000"));
    CHECK_EQ(got.result, std::string("ai_done"));
    CHECK_EQ(got.duration_sec, 65);
    CHECK(got.ai_involved);
    CHECK_EQ(got.rx_packets, 100);
    CHECK_EQ(got.tx_packets, 110);
    CHECK_EQ(got.rx_lost, 2);
    CHECK(got.jitter_ms > 12.4 && got.jitter_ms < 12.6);
    CHECK_EQ(got.tool_calls_json, std::string("{\"transfer_to_human\":1}"));
    CHECK(got.transfer_requested);
    CHECK_EQ(got.transfer_result, std::string("success"));
    CHECK_EQ(got.in_business_hours, -1);
    CHECK_EQ(got.config_version, -1);
    CHECK_EQ(got.backend_connect_ms, 320);
    CHECK_EQ(got.first_audio_ms, 540);
    CHECK_EQ(got.user_turns, 2);
    CHECK_EQ(got.summary_json, std::string("{\"text\":\"ok\"}"));

    CHECK(f.repo->get_by_call_id("sip-c-1", got));
    CHECK_EQ(got.id, std::string("c-1"));

    got.result = "transferred";
    got.transfer_target = "8005";
    got.ended_at = got.started_at + 90000;
    std::string err;
    CHECK(f.repo->update(got, &err));
    CallRecord after;
    CHECK(f.repo->get("c-1", after));
    CHECK_EQ(after.result, std::string("transferred"));
    CHECK_EQ(after.transfer_target, std::string("8005"));
    CHECK_EQ(after.ended_at, got.ended_at);

    CHECK(f.repo->attach_recording("c-1", "rec-1"));
    CHECK(f.repo->update_transcript_status("c-1", "done"));
    CHECK(f.repo->update_mail_status("c-1", "sent"));
    CHECK(f.repo->get("c-1", after));
    CHECK_EQ(after.recording_id, std::string("rec-1"));
    CHECK_EQ(after.transcript_status, std::string("done"));
    CHECK_EQ(after.mail_status, std::string("sent"));

    CHECK(!f.repo->get("missing", after));
}

TEST(records_filters_search_and_paging) {
    RecordFixture f;
    const int64_t base = 1766628000000LL;
    CHECK(f.db.exec("INSERT INTO contacts(id,name,number) VALUES('ct-1','张伟','13800138000');"));
    f.add("c-1", "in", "13800138000", "answered", 30, base + 1000, false, "ct-1");
    f.add("c-2", "in", "13900139000", "missed", 0, base + 2000);
    f.add("c-3", "in", "13700137000", "rejected", 0, base + 3000);
    f.add("c-4", "out", "13600136000", "unanswered", 0, base + 4000);
    f.add("c-5", "out", "13500135000", "ai_done", 40, base + 5000, true);
    f.add("c-6", "in", "13400134000", "failed", 0, base + 6000);

    CallRecordQuery q;
    CHECK_EQ(f.repo->count(q), 6);
    CHECK_EQ(static_cast<int>(f.repo->list(q).size()), 6);
    {
        auto all = f.repo->list(q);
        CHECK(!all.empty());
        if (!all.empty()) CHECK_EQ(all[0].id, std::string("c-6"));  // 默认按时间倒序
    }

    q.filter = "in";
    CHECK_EQ(f.repo->count(q), 4);
    q.filter = "out";
    CHECK_EQ(f.repo->count(q), 2);
    q.filter = "missed";
    CHECK_EQ(f.repo->count(q), 2);  // missed + rejected
    q.filter = "ai";
    CHECK_EQ(f.repo->count(q), 1);
    q.filter = "all";

    // 按联系人姓名搜索（LEFT JOIN contacts）
    q.search = "张伟";
    auto by_name = f.repo->list(q);
    CHECK_EQ(static_cast<int>(by_name.size()), 1);
    if (!by_name.empty()) CHECK_EQ(by_name[0].contact_name, std::string("张伟"));
    // 按号码 / 内部 ID / Call-ID 搜索
    q.search = "1390013";
    CHECK_EQ(f.repo->count(q), 1);
    q.search = "c-5";
    CHECK_EQ(f.repo->count(q), 1);
    q.search = "sip-c-4";
    CHECK_EQ(f.repo->count(q), 1);
    // 搜索串中的通配符被当作参数，不产生注入
    q.search = "' OR 1=1 --";
    CHECK_EQ(f.repo->count(q), 0);
    q.search.clear();

    // 时间范围与分页（升序）
    q.from_ms = base + 2000;
    q.to_ms = base + 5000;
    q.descending = false;
    auto ranged = f.repo->list(q);
    CHECK_EQ(static_cast<int>(ranged.size()), 4);
    if (ranged.size() == 4) {
        CHECK_EQ(ranged[0].id, std::string("c-2"));
        CHECK_EQ(ranged[3].id, std::string("c-5"));
    }
    q.limit = 2;
    q.offset = 1;
    auto page = f.repo->list(q);
    CHECK_EQ(static_cast<int>(page.size()), 2);
    if (page.size() == 2) CHECK_EQ(page[0].id, std::string("c-3"));

    auto recent = f.repo->recent(2);
    CHECK_EQ(static_cast<int>(recent.size()), 2);
    if (!recent.empty()) CHECK_EQ(recent[0].id, std::string("c-6"));
}

TEST(records_stats_today) {
    RecordFixture f;
    const int64_t now = 1766628000000LL;
    const int64_t day = start_of_day_local(now);
    // 今天：外呼 4 通（2 接通：30s、50s；2 未接），呼入 2 通（1 接通 20s、1 未接）
    f.add("c-1", "out", "10001", "answered", 30, day + 3600000);
    f.add("c-2", "out", "10002", "answered", 50, day + 3700000);
    f.add("c-3", "out", "10003", "unanswered", 0, day + 3800000);
    f.add("c-4", "out", "10004", "failed", 0, day + 3900000);
    f.add("c-5", "in", "10005", "answered", 20, day + 4000000);
    f.add("c-6", "in", "10006", "missed", 0, day + 4100000);
    // 昨天：不计入今日
    f.add("c-7", "out", "10007", "answered", 100, day - 3600000);

    TodayStats s = f.repo->stats_today(now);
    CHECK_EQ(s.outbound_count, 4);
    CHECK_EQ(s.connected_count, 3);        // 今日全部接通（含呼入 1 通）
    CHECK_EQ(s.answer_rate_percent, 50);   // 2/4 外呼接通
    CHECK_EQ(s.avg_duration_sec, 33);      // (30+50+20)/3 = 33

    // 无记录时全部为 0
    RecordFixture empty;
    TodayStats z = empty.repo->stats_today(now);
    CHECK_EQ(z.outbound_count, 0);
    CHECK_EQ(z.connected_count, 0);
    CHECK_EQ(z.answer_rate_percent, 0);
    CHECK_EQ(z.avg_duration_sec, 0);
}

TEST(records_csv_export_safety) {
    // 防公式注入
    CHECK_EQ(CallRecordRepository::csv_safe("=1+1"), std::string("'=1+1"));
    CHECK_EQ(CallRecordRepository::csv_safe("+123"), std::string("'+123"));
    CHECK_EQ(CallRecordRepository::csv_safe("-2"), std::string("'-2"));
    CHECK_EQ(CallRecordRepository::csv_safe("@cmd"), std::string("'@cmd"));
    CHECK_EQ(CallRecordRepository::csv_safe("\t=1"), std::string("'\t=1"));
    CHECK_EQ(CallRecordRepository::csv_safe("普通文本"), std::string("普通文本"));
    CHECK_EQ(CallRecordRepository::csv_safe("a,b"), std::string("\"a,b\""));
    CHECK_EQ(CallRecordRepository::csv_safe("he said \"hi\""), std::string("\"he said \"\"hi\"\"\""));
    // 注入前缀后再含逗号，仍正确加引号
    CHECK_EQ(CallRecordRepository::csv_safe("=a,b"), std::string("\"'=a,b\""));

    CallRecord r;
    r.id = "c-1";
    r.direction = "in";
    r.number = "13800138000";
    r.number_masked = "138****8000";
    r.result = "answered";
    r.duration_sec = 30;
    r.started_at = 1766628000000LL;
    r.ended_at = 1766628030000LL;
    r.account_id = "acc_1";
    r.agent_ext = "8001";
    r.ai_involved = false;
    r.transcript_status = "done";

    CallRecord evil;
    evil.id = "c-2";
    evil.direction = "out";
    evil.number = "=HYPERLINK(\"http://x\")";
    evil.number_masked = "=HYPERLINK(\"http://x\")";
    evil.contact_name = "@evil";
    evil.result = "unanswered";
    evil.duration_sec = 0;
    evil.started_at = 1766628000000LL;

    const std::string csv = CallRecordRepository::to_csv({r, evil}, true);
    CHECK(csv.rfind("\xEF\xBB\xBF", 0) == 0);  // UTF-8 BOM
    CHECK(csv.find("通话ID,方向,联系人,号码,结果,时长(秒),开始时间,结束时间,线路,坐席,是否AI,转写状态,"
                   "录音文件,录音保留至\r\n") != std::string::npos);
    CHECK(csv.find("c-1,呼入,陌生号码,138****8000,已接通,30,") != std::string::npos);
    CHECK(csv.find(",acc_1,8001,否,已转写,") != std::string::npos);
    CHECK(csv.find("'@evil") != std::string::npos);
    CHECK(csv.find("\"'=HYPERLINK(\"\"http://x\"\")\"") != std::string::npos);

    // 不脱敏时输出原号码
    const std::string plain = CallRecordRepository::to_csv({r}, false);
    CHECK(plain.find(",13800138000,") != std::string::npos);
}

TEST(records_recover_interrupted_on_startup) {
    RecordFixture f;
    const int64_t base = 1766628000000LL;
    CallRecord active;
    active.id = "c-open";
    active.direction = "in";
    active.number = "13800138000";
    active.result = "answered";
    active.duration_sec = 12;
    active.started_at = base;
    active.ended_at = 0;  // 进程崩溃前未定稿
    CHECK(f.repo->insert(active));
    f.add("c-done", "in", "13900139000", "answered", 10, base);

    CHECK_EQ(f.repo->recover_interrupted(), 1);
    CallRecord got;
    CHECK(f.repo->get("c-open", got));
    CHECK_EQ(got.outcome, std::string("interrupted"));
    CHECK_EQ(got.end_reason, std::string("process_restart"));
    CHECK_EQ(got.result, std::string("failed"));
    CHECK_EQ(got.failure_stage, std::string("cleanup"));
    CHECK_EQ(got.duration_sec, 0);
    CHECK(f.repo->get("c-done", got));
    CHECK_EQ(got.result, std::string("answered"));
    CHECK_EQ(got.duration_sec, 10);
    // 幂等：再次启动没有待恢复记录
    CHECK_EQ(f.repo->recover_interrupted(), 0);
}

TEST(call_result_mapping) {
    CHECK_EQ(outcome_for_end_reason("caller_hangup"), std::string("completed"));
    CHECK_EQ(outcome_for_end_reason("ai_hangup"), std::string("completed"));
    CHECK_EQ(outcome_for_end_reason("max_duration"), std::string("completed"));
    CHECK_EQ(outcome_for_end_reason("transferred"), std::string("transferred"));
    CHECK_EQ(outcome_for_end_reason("busy"), std::string("rejected"));
    CHECK_EQ(outcome_for_end_reason("duplicate_caller"), std::string("rejected"));
    CHECK_EQ(outcome_for_end_reason("ai_unavailable_redirected"), std::string("rejected"));
    CHECK_EQ(outcome_for_end_reason("ai_unavailable_no_target"), std::string("rejected"));
    CHECK_EQ(outcome_for_end_reason("backend_disconnected"), std::string("failed"));
    CHECK_EQ(outcome_for_end_reason("setup_error"), std::string("failed"));
    CHECK_EQ(outcome_for_end_reason("error"), std::string("failed"));
    CHECK_EQ(outcome_for_end_reason("shutdown"), std::string("interrupted"));
    CHECK_EQ(outcome_for_end_reason("process_restart"), std::string("interrupted"));

    CHECK(is_known_end_reason("caller_hangup"));
    CHECK(is_known_end_reason("max_duration"));
    CHECK(!is_known_end_reason("whatever"));
    CHECK(is_valid_failure_stage("answer"));
    CHECK(is_valid_failure_stage("backend_connect"));
    CHECK(is_valid_failure_stage("cleanup"));
    CHECK(!is_valid_failure_stage("nope"));

    // 呼入 AI 完成
    CHECK_EQ(to_string(derive_result("in", "ai_hangup", "completed", true, true, false)),
             std::string("ai_done"));
    // 呼入普通接通 / 未接 / 拒接 / 失败
    CHECK_EQ(to_string(derive_result("in", "caller_hangup", "completed", true, false, false)),
             std::string("answered"));
    CHECK_EQ(to_string(derive_result("in", "caller_hangup", "completed", false, false, false)),
             std::string("missed"));
    CHECK_EQ(to_string(derive_result("in", "caller_hangup", "rejected", false, false, true)),
             std::string("rejected"));
    CHECK_EQ(to_string(derive_result("in", "setup_error", "failed", false, false, false)),
             std::string("failed"));
    // 呼出：接通 / 转接 / 未接听 / 失败 / 取消（拒接归为 rejected）
    CHECK_EQ(to_string(derive_result("out", "caller_hangup", "completed", true, false, false)),
             std::string("answered"));
    CHECK_EQ(to_string(derive_result("out", "transferred", "transferred", true, false, false)),
             std::string("transferred"));
    CHECK_EQ(to_string(derive_result("out", "busy", "rejected", false, false, false)),
             std::string("rejected"));
    CHECK_EQ(to_string(derive_result("out", "", "", false, false, false)),
             std::string("unanswered"));
    CHECK_EQ(to_string(derive_result("out", "error", "failed", false, false, false)),
             std::string("failed"));
    CHECK_EQ(to_string(derive_result("out", "setup_error", "failed", false, false, false)),
             std::string("failed"));
    CHECK_EQ(to_string(derive_result("out", "shutdown", "interrupted", false, false, false)),
             std::string("failed"));
}
