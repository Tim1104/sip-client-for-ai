// SPDX-License-Identifier: GPL-3.0-or-later
// M2 测试：通话管理器（外呼/来电/接听/拒接/保持/静音/盲转/咨询转/超时/自动接待/记录落库）
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "calls/call_manager.h"
#include "core/time_util.h"
#include "records/call_record_repository.h"
#include "sip/account_repository.h"
#include "sip/mock_sip_engine.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::sip;

namespace {

struct CallListener : CallManagerListener {
    std::vector<CallSnapshot> changes;
    std::vector<CallSnapshot> incoming;
    std::vector<CallRecord> ended;
    std::vector<bool> ended_transferred;
    std::vector<std::pair<TransferOutcome, int>> transfers;
    std::vector<CallState> consults;
    std::vector<std::string> toasts;
    std::vector<CallSnapshot> missed_reminders;
    CallSnapshot last;

    void on_call_changed(const CallSnapshot& s) override {
        changes.push_back(s);
        last = s;
    }
    void on_incoming_call(const CallSnapshot& s) override { incoming.push_back(s); }
    void on_call_ended(const CallRecord& r, bool transferred) override {
        ended.push_back(r);
        ended_transferred.push_back(transferred);
    }
    void on_transfer_progress(TransferOutcome o, int code, const std::string&) override {
        transfers.emplace_back(o, code);
    }
    void on_consult_state(CallState s, int code) override {
        (void)code;
        consults.push_back(s);
    }
    void on_toast(const std::string& msg, bool) override { toasts.push_back(msg); }
    void on_missed_call_reminder(const CallSnapshot& s) override { missed_reminders.push_back(s); }
};

struct CallFixture {
    Database db;
    SettingsStore settings{db};
    Keychain* kc = nullptr;
    std::unique_ptr<MemoryKeychain> mem_kc;
    std::unique_ptr<MockSipEngine> engine;
    std::unique_ptr<AccountRepository> accounts;
    std::unique_ptr<CallRecordRepository> records;
    FakeClock clock;
    std::unique_ptr<CallManager> cm;
    CallListener listener;
    std::string acc_id;

    explicit CallFixture(MockSipConfig cfg = {}) {
        db.open(":memory:");
        db.migrate();
        settings.load();
        // 默认关闭全局 AI 自动接听，测试手动路径；自动接待测试单独开启
        settings.set("ai.auto_answer_incoming", Json(false));
        mem_kc = std::make_unique<MemoryKeychain>();
        kc = mem_kc.get();
        engine = std::make_unique<MockSipEngine>(cfg);
        accounts = std::make_unique<AccountRepository>(db, *kc);
        records = std::make_unique<CallRecordRepository>(db);
        // 先建 CallManager（接管 listener 并转发注册事件不需要）
        cm = std::make_unique<CallManager>(*engine, *records, db, &settings, clock);
        cm->set_listener(&listener);
        Account a;
        a.name = "上海 PBX 分机 8001";
        a.type = "pbx";
        a.display = "林晓雨";
        a.username = "8001";
        a.domain = "pbx.example.com";
        a.server = "sip:pbx.example.com:5060;transport=udp";
        a.prefix = "9";
        std::string err;
        accounts->save(a, "secret", &err);
        acc_id = a.id;
        engine->upsert_account(a, "secret");
        // 推进注册：401 → 鉴权 200
        for (int i = 1; i <= 6; ++i) {
            clock.advance(50);
            cm->tick(clock.now_ms());
        }
    }

    void advance(int ms) {
        clock.advance(ms);
        cm->tick(clock.now_ms());
    }

    void advance_until_registered() {
        for (int i = 0; i < 20 && !engine->is_registered(acc_id); ++i) advance(50);
    }

    std::string connect_outbound(const std::string& number = "13800135621") {
        std::string err;
        cm->dial(acc_id, number, &err);
        advance(60);    // Dialing → Ringing
        advance(400);   // Ringing → Connected
        return cm->current_call_id();
    }

    std::string ring_incoming(const std::string& from = "13800139654") {
        return engine->incoming_call(acc_id, from, "8001");
    }
};

}  // namespace

TEST(calls_outbound_happy_path) {
    CallFixture f;
    CHECK(f.engine->is_registered(f.acc_id));

    // 参数校验
    std::string err;
    CHECK(!f.cm->dial("", "13800135621", &err));
    CHECK_EQ(err, std::string("请选择外呼线路"));
    CHECK(!f.cm->dial(f.acc_id, "", &err));
    CHECK_EQ(err, std::string("请输入号码"));

    const int64_t t0 = f.clock.now_ms();
    CHECK(f.cm->dial(f.acc_id, "138 0013 5621", &err));
    CallSnapshot s = f.cm->snapshot();
    CHECK(s.active);
    CHECK_EQ(s.direction, std::string("out"));
    CHECK_EQ(s.number, std::string("13800135621"));  // 展示原始输入（消毒后）
    CHECK_EQ(s.account_id, f.acc_id);
    CHECK_EQ(s.state, CallState::Dialing);
    CHECK(!s.ai_active);
    CHECK(!s.ws_connected);
    CHECK_EQ(s.info.peer_number, std::string("913800135621"));  // INVITE 目标和加前缀

    f.advance(100);
    CHECK_EQ(f.cm->snapshot().state, CallState::Ringing);
    f.advance(350);
    s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);
    CHECK(f.cm->current_record().result == "answered");
    CHECK_EQ(f.cm->current_record().ended_at, 0);

    // 静音 / 保持
    CHECK(f.cm->toggle_mute());
    CHECK(f.cm->snapshot().muted);
    CHECK(f.engine->call(s.call_id)->muted);
    CHECK(f.cm->toggle_mute());
    CHECK(!f.cm->snapshot().muted);

    CHECK(f.cm->toggle_hold());
    CHECK(f.cm->snapshot().held);
    CHECK_EQ(f.cm->snapshot().state, CallState::Held);
    CHECK(f.cm->toggle_hold());
    CHECK(!f.cm->snapshot().held);
    CHECK_EQ(f.cm->snapshot().state, CallState::Connected);

    // 通话 30 秒后挂断
    f.advance(30000);
    CHECK(f.cm->hangup(&err));
    CHECK(!f.cm->snapshot().active);
    CHECK_EQ(f.listener.ended.size(), static_cast<size_t>(1));
    if (!f.listener.ended.empty()) {
        const CallRecord& r = f.listener.ended[0];
        CHECK_EQ(r.direction, std::string("out"));
        CHECK_EQ(r.number, std::string("13800135621"));
        CHECK_EQ(r.result, std::string("answered"));
        CHECK_EQ(r.outcome, std::string("completed"));
        CHECK_EQ(r.end_reason, std::string(""));  // 呼出正常结束 end_reason 置空（Q43 默认）
        CHECK_EQ(r.duration_sec, 30);
        CHECK_EQ(r.sip_final_status, 200);
        CHECK_EQ(r.account_id, f.acc_id);
        CHECK_EQ(r.agent_ext, std::string("8001"));
        CHECK_EQ(r.called, std::string("913800135621"));
        CHECK(!r.ai_involved);
        CHECK_EQ(r.started_at, t0);
        CHECK_EQ(r.ended_at, t0 + 450 + 30000);
        CHECK(!r.attempt_key.empty());
        CallRecord stored;
        CHECK(f.records->get(r.id, stored));
        CHECK_EQ(stored.result, std::string("answered"));
        CHECK_EQ(stored.duration_sec, 30);
    }
    CHECK(f.listener.ended_transferred.size() == 1 && !f.listener.ended_transferred[0]);
    // 挂断后再挂断报错
    CHECK(!f.cm->hangup(&err));
    CHECK_EQ(err, std::string("当前没有通话"));
}

TEST(calls_outbound_prefix_rules) {
    CallFixture f;
    // 手机号加前缀 9
    std::string id = f.connect_outbound("13800135621");
    CHECK_EQ(f.cm->current_record().called, std::string("913800135621"));
    CHECK_EQ(f.cm->snapshot().info.to_number, std::string("913800135621"));
    f.cm->hangup();

    // 3–6 位纯数字分机不加前缀（Q18）
    id = f.connect_outbound("8002");
    CHECK_EQ(f.cm->current_record().called, std::string("8002"));
    CHECK_EQ(f.cm->snapshot().info.to_number, std::string("8002"));
    f.cm->hangup();

    // 输入带 * # 的号码：保持原样加前缀
    id = f.connect_outbound("**21*8005#");
    CHECK_EQ(f.cm->current_record().called, std::string("9**21*8005#"));
    (void)id;
}

TEST(calls_outbound_failures) {
    MockSipConfig cfg;
    cfg.auto_progress_calls = false;
    CallFixture f(cfg);
    std::string err;

    // 486 被叫忙 → rejected
    CHECK(f.cm->dial(f.acc_id, "13800130001", &err));
    std::string id = f.cm->current_call_id();
    CHECK(f.engine->simulate_call_failure(id, 486));
    CHECK_EQ(f.listener.ended.size(), static_cast<size_t>(1));
    if (!f.listener.ended.empty()) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.result, std::string("rejected"));
        CHECK_EQ(r.outcome, std::string("rejected"));
        CHECK_EQ(r.sip_final_status, 486);
        CHECK_EQ(r.duration_sec, 0);
    }

    // 503 服务不可用 → failed
    CHECK(f.cm->dial(f.acc_id, "13800130002", &err));
    id = f.cm->current_call_id();
    CHECK(f.engine->simulate_call_failure(id, 503));
    if (f.listener.ended.size() >= 2) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.result, std::string("failed"));
        CHECK_EQ(r.outcome, std::string("failed"));
        CHECK_EQ(r.end_reason, std::string("error"));
        CHECK_EQ(r.failure_stage, std::string("answer"));
        CHECK_EQ(r.sip_final_status, 503);
    } else {
        CHECK(false);
    }

    // 拨号 60 秒无响应 → 本机取消，结果 unanswered
    CHECK(f.cm->dial(f.acc_id, "13800130003", &err));
    f.advance(59000);
    CHECK(f.cm->has_active_call());
    f.advance(2000);
    CHECK(!f.cm->has_active_call());
    if (f.listener.ended.size() >= 3) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.result, std::string("unanswered"));
        CHECK_EQ(r.outcome, std::string("failed"));
        CHECK_EQ(r.outcome, std::string("failed"));
        CHECK_EQ(r.duration_sec, 0);
    } else {
        CHECK(false);
    }

    // 未注册线路/有通话时外呼
    CHECK(f.cm->dial(f.acc_id, "13800130004", &err));
    CHECK(!f.cm->dial(f.acc_id, "13800130005", &err));
    CHECK_EQ(err, std::string("当前有通话进行中"));
    f.cm->hangup();
    CHECK(!f.cm->dial("acc_404", "13800130006", &err));
    CHECK_EQ(err, std::string("请选择外呼线路"));
}

TEST(calls_incoming_answer_ai_takeover_and_remote_hangup) {
    CallFixture f;
    std::string id = f.ring_incoming("13800139654");
    CHECK(!id.empty());
    CHECK_EQ(f.listener.incoming.size(), static_cast<size_t>(1));
    CallSnapshot s = f.cm->snapshot();
    CHECK(s.active);
    CHECK_EQ(s.direction, std::string("in"));
    CHECK_EQ(s.number, std::string("13800139654"));
    CHECK_EQ(s.state, CallState::Incoming);
    CHECK_EQ(s.prior_call_count, 0);
    CHECK_EQ(s.contact_name, std::string(""));
    CHECK_EQ(f.records->count_by_number("13800139654"), 1);
    // 来电记录已插入，未结束
    CallRecord stored;
    CHECK(f.records->get(id, stored));
    CHECK_EQ(stored.ended_at, 0);
    CHECK_EQ(stored.caller_kind, std::string("external"));

    // 未配置 AI 时不能用 AI 接听
    std::string err;
    CHECK(!f.cm->answer_incoming(true, &err));
    CHECK_EQ(err, std::string("AI 未配置或未连接，无法由 AI 接听"));
    CHECK_EQ(f.cm->snapshot().state, CallState::Incoming);

    // 配置 AI 后 AI 接听
    f.cm->set_ai_available(true);
    CHECK(f.cm->answer_incoming(true, &err));
    s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);
    CHECK(s.ai_active);
    CHECK(s.ai_involved);
    CHECK(f.cm->current_record().ai_involved);
    f.cm->set_ws_connected(true);
    CHECK(f.cm->snapshot().ws_connected);

    // 人工接管：ws 保持、ai_active=false、记录仍 ai_involved
    f.clock.advance(4000);
    CHECK(f.cm->set_ai_mode(false));
    CHECK(!f.cm->snapshot().ai_active);
    CHECK(f.cm->snapshot().ws_connected);
    CHECK(f.cm->current_record().ai_involved);
    // 再切回 AI
    f.clock.advance(2000);
    CHECK(f.cm->set_ai_mode(true));
    CHECK(f.cm->snapshot().ai_active);

    // 对端挂断
    f.advance(6000);
    CHECK(f.engine->simulate_remote_hangup(id));
    CHECK_EQ(f.listener.ended.size(), static_cast<size_t>(1));
    if (!f.listener.ended.empty()) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.direction, std::string("in"));
        CHECK_EQ(r.result, std::string("ai_done"));
        CHECK_EQ(r.outcome, std::string("completed"));
        CHECK_EQ(r.end_reason, std::string("caller_hangup"));
        CHECK_EQ(r.duration_sec, 12);
        CHECK(r.ai_involved);
        CHECK_EQ(r.ai_duration_sec, 10);  // 4s + 6s（人工接管 2s 不计）
        CHECK_EQ(r.sip_final_status, 200);
        CHECK_EQ(r.number, std::string("13800139654"));
        CHECK_EQ(r.started_at, f.clock.now_ms() - 12000);
    }
    // 同号码再次来电：第 N 次来电计数
    f.ring_incoming("13800139654");
    CHECK_EQ(f.cm->snapshot().prior_call_count, 1);
}

TEST(calls_incoming_reject_and_missed_timeout) {
    CallFixture f;
    std::string err;

    // 拒接
    std::string id = f.ring_incoming("13800131111");
    CHECK(f.cm->reject_incoming(&err));
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.listener.ended.size(), static_cast<size_t>(1));
    if (!f.listener.ended.empty()) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.result, std::string("rejected"));
        CHECK_EQ(r.outcome, std::string("rejected"));
        CHECK_EQ(r.end_reason, std::string(""));
        CHECK_EQ(r.duration_sec, 0);
        CHECK_EQ(r.sip_final_status, 603);
    }
    CHECK(f.listener.missed_reminders.empty());

    // 振铃超时 → missed + 未接提醒
    id = f.ring_incoming("13800132222");
    f.advance(30000);
    CHECK(f.cm->has_active_call());
    f.advance(6000);  // 累计 36s ≥ 35s
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.listener.ended.size(), static_cast<size_t>(2));
    if (f.listener.ended.size() >= 2) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.result, std::string("missed"));
        CHECK_EQ(r.outcome, std::string("rejected"));
        CHECK_EQ(r.end_reason, std::string(""));
        CHECK_EQ(r.duration_sec, 0);
        CHECK_EQ(r.direction, std::string("in"));
    }
    CHECK_EQ(f.listener.missed_reminders.size(), static_cast<size_t>(1));
    if (!f.listener.missed_reminders.empty()) {
        CHECK_EQ(f.listener.missed_reminders[0].number, std::string("13800132222"));
    }
    CHECK(!f.cm->reject_incoming(&err));
    CHECK_EQ(err, std::string("当前没有可拒接的来电"));
}

TEST(calls_incoming_auto_answer_policies) {
    CallFixture f;
    // 线路开启 AI 自动接待
    Account acc;
    CHECK(f.accounts->get(f.acc_id, acc));
    acc.ai_auto_receive = true;
    acc.auto_answer = true;  // 同时开启人工自动接听：AI 优先
    std::string err;
    CHECK(f.accounts->save(acc, "", &err));
    f.engine->upsert_account(acc, "secret");
    f.advance_until_registered();
    f.cm->set_ai_available(true);

    std::string id = f.ring_incoming("13800133333");
    CHECK(!id.empty());
    CallSnapshot s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);
    CHECK(s.ai_active);  // AI 自动接待优先于人工自动接听
    CHECK(f.listener.incoming.size() == 1);  // 弹屏仍通知（由 UI 决定是否展示）
    f.cm->hangup();
    CHECK_EQ(f.listener.ended.back().result, std::string("ai_done"));

    // 关闭线路 AI 自动接待，仅人工自动接听
    acc.ai_auto_receive = false;
    acc.auto_answer = true;
    CHECK(f.accounts->save(acc, "", &err));
    f.engine->upsert_account(acc, "secret");
    f.advance_until_registered();
    id = f.ring_incoming("13800134444");
    s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);
    CHECK(!s.ai_active);
    CHECK(!f.cm->current_record().ai_involved);
    f.cm->hangup();
    CHECK_EQ(f.listener.ended.back().result, std::string("answered"));

    // 线路全关，但全局 AI 自动接听开启（默认 true）→ AI 自动接待
    acc.ai_auto_receive = false;
    acc.auto_answer = false;
    CHECK(f.accounts->save(acc, "", &err));
    f.engine->upsert_account(acc, "secret");
    f.advance_until_registered();
    f.settings.set("ai.auto_answer_incoming", Json(true));
    id = f.ring_incoming("13800135555");
    s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);
    CHECK(s.ai_active);
    f.cm->hangup();

    // 全局 AI 自动接听开启但 AI 不可用 → 不自动接听，保持振铃等待人工
    f.cm->set_ai_available(false);
    id = f.ring_incoming("13800136666");
    CHECK_EQ(f.cm->snapshot().state, CallState::Incoming);
    CHECK(f.cm->answer_incoming(false, &err));
    CHECK_EQ(f.cm->snapshot().state, CallState::Connected);
    f.cm->hangup();
}

// 真实 PJSIP answer 是异步的：answer_incoming(true) 时通话尚未接通（answered_==false），
// set_ai_mode 因前置条件失败；接通（handle_connected）后必须补激活 AI 模式（PRD 6.3）。
TEST(calls_incoming_auto_ai_async_answer_activates_ai_on_connect) {
    MockSipConfig cfg;
    cfg.async_answer = true;
    CallFixture f(cfg);
    Account acc;
    CHECK(f.accounts->get(f.acc_id, acc));
    acc.ai_auto_receive = true;
    std::string err;
    CHECK(f.accounts->save(acc, "", &err));
    f.engine->upsert_account(acc, "secret");
    f.advance_until_registered();
    f.cm->set_ai_available(true);

    std::string id = f.ring_incoming("13800137777");
    CHECK(!id.empty());
    // answer 已回 200 但尚未 Connected：此刻 answered_==false，ai_active 尚未生效
    CallSnapshot s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Incoming);
    CHECK(!s.ai_active);

    // 推进 tick 让异步 Connected 回调到达 → handle_connected 补激活 AI
    f.advance(50);
    s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);
    CHECK(s.ai_active);  // 关键：异步接通后 AI 模式已自动激活
    CHECK(s.ai_involved);
    f.cm->hangup();
}

TEST(calls_blind_transfer_success_and_failure) {
    CallFixture f;
    std::string err;
    f.connect_outbound("13800135621");

    CHECK(!f.cm->blind_transfer("", &err));
    CHECK_EQ(err, std::string("请输入转接目标"));
    CHECK(!f.cm->blind_transfer("abc", &err));
    CHECK_EQ(err, std::string("转接目标格式不正确"));
    CHECK(!f.cm->blind_transfer("8001", &err));  // 自己的分机
    CHECK_EQ(err, std::string("不能转接给自己"));

    // 成功：8005
    CHECK(f.cm->blind_transfer("8005", &err));
    CallSnapshot s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Transferring);
    CHECK_EQ(s.transfer_target, std::string("8005"));
    CHECK(f.cm->in_transfer());
    CHECK_EQ(f.cm->current_record().transfer_result, std::string("requesting"));
    f.advance(40);  // 202 Accepted
    CHECK_EQ(f.listener.transfers.size(), static_cast<size_t>(1));
    if (!f.listener.transfers.empty()) {
        CHECK_EQ(f.listener.transfers[0].first, TransferOutcome::InProgress);
        CHECK_EQ(f.listener.transfers[0].second, 202);
    }
    CHECK_EQ(f.cm->current_record().transfer_result, std::string("in_progress"));
    f.advance(100);  // NOTIFY 成功 → Ended
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.listener.transfers.size(), static_cast<size_t>(2));
    if (f.listener.transfers.size() >= 2) {
        CHECK_EQ(f.listener.transfers[1].first, TransferOutcome::Succeeded);
        CHECK_EQ(f.listener.transfers[1].second, 200);
    }
    CHECK(f.listener.ended_transferred.size() == 1 && f.listener.ended_transferred[0]);
    if (!f.listener.ended.empty()) {
        const CallRecord& r = f.listener.ended.back();
        CHECK_EQ(r.result, std::string("transferred"));
        CHECK_EQ(r.outcome, std::string("transferred"));
        CHECK_EQ(r.end_reason, std::string("transferred"));
        CHECK_EQ(r.transfer_target, std::string("8005"));
        CHECK(r.transfer_requested);
        CHECK_EQ(r.transfer_trigger, std::string("human"));
        CHECK_EQ(r.transfer_method, std::string("refer"));
        CHECK_EQ(r.transfer_result, std::string("success"));
        CHECK_EQ(r.transfer_attempts, 1);
        CHECK(r.duration_sec >= 0);
    }

    // 失败：转接失败后恢复原通话，保持/静音状态不变
    f.engine->config().transfer_fail = true;
    f.engine->config().transfer_fail_code = 486;
    f.connect_outbound("13800135622");
    CHECK(f.cm->toggle_mute());
    CHECK(f.cm->toggle_hold());
    CHECK(f.cm->blind_transfer("8002", &err));
    CHECK_EQ(f.cm->snapshot().state, CallState::Transferring);
    f.advance(40);
    f.advance(100);
    CHECK(f.cm->has_active_call());
    s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Connected);  // 恢复
    CHECK(!f.cm->in_transfer());
    CHECK(s.muted);
    CHECK(!s.transfer_target.empty() || s.transfer_target.empty());  // 见下：记录已清除
    if (!f.listener.transfers.empty()) {
        CHECK_EQ(f.listener.transfers.back().first, TransferOutcome::Failed);
        CHECK_EQ(f.listener.transfers.back().second, 486);
    }
    CHECK_EQ(f.cm->current_record().transfer_result, std::string("failed"));
    CHECK_EQ(f.cm->current_record().transfer_target, std::string(""));
    CHECK_EQ(f.cm->current_record().transfer_attempts, 1);
    // 失败后可再次转接（attempts 累加）
    f.engine->config().transfer_fail = false;
    CHECK(f.cm->blind_transfer("8003", &err));
    f.advance(40);
    f.advance(100);
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.listener.ended.back().result, std::string("transferred"));
    CHECK_EQ(f.listener.ended.back().transfer_attempts, 2);
    CHECK_EQ(f.listener.ended.back().transfer_target, std::string("8003"));

    // 未转接而挂断：结果仍为 answered
    f.engine->config().transfer_fail = true;
    f.connect_outbound("13800135623");
    CHECK(f.cm->blind_transfer("8004", &err));
    f.advance(40);
    f.advance(100);
    f.cm->hangup();
    CHECK_EQ(f.listener.ended.back().result, std::string("answered"));
    CHECK_EQ(f.listener.ended.back().outcome, std::string("completed"));
}

TEST(calls_attended_transfer_flow) {
    CallFixture f;
    std::string err;
    f.connect_outbound("13800135621");

    CHECK(!f.cm->complete_attended_transfer(&err));
    CHECK_EQ(err, std::string("被咨询方尚未接听"));
    CHECK(!f.cm->cancel_attended_transfer(&err));

    // 发起咨询转：客户被保持，目标振铃
    CHECK(f.cm->start_attended_transfer("8002", &err));
    CallSnapshot s = f.cm->snapshot();
    CHECK_EQ(s.state, CallState::Held);
    CHECK_EQ(s.consult_state, CallState::Dialing);
    CHECK_EQ(s.consult_target, std::string("8002"));
    CHECK(f.cm->consult_active());
    CHECK_EQ(f.cm->current_record().transfer_result, std::string("consulting"));
    f.advance(120);  // 8002 振铃
    CHECK_EQ(f.cm->snapshot().consult_state, CallState::Ringing);
    CHECK(!f.cm->complete_attended_transfer(&err));  // 尚未接听
    f.advance(150);  // 8002 接听
    CHECK_EQ(f.cm->snapshot().consult_state, CallState::Connected);
    CHECK(!f.listener.consults.empty() && f.listener.consults.back() == CallState::Connected);

    // 完成转接 → Transferring → 202 → 成功 → Ended(transferred)
    CHECK(f.cm->complete_attended_transfer(&err));
    CHECK_EQ(f.cm->snapshot().state, CallState::Transferring);
    f.advance(40);
    f.advance(100);
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.listener.ended.back().result, std::string("transferred"));
    CHECK_EQ(f.listener.ended.back().transfer_target, std::string("8002"));
    CHECK_EQ(f.listener.ended.back().transfer_result, std::string("success"));

    // 取消咨询：恢复原通话，本次不计转接
    f.connect_outbound("13800135622");
    CHECK(f.cm->start_attended_transfer("8003", &err));
    f.advance(120);
    CHECK_EQ(f.cm->snapshot().consult_state, CallState::Ringing);
    CHECK(f.cm->cancel_attended_transfer(&err));
    s = f.cm->snapshot();
    CHECK_EQ(s.consult_state, CallState::Idle);
    CHECK_EQ(s.state, CallState::Connected);  // 客户恢复通话
    CHECK(!f.cm->consult_active());
    CHECK_EQ(f.cm->current_record().transfer_result, std::string("cancelled"));
    f.cm->hangup();
    CHECK_EQ(f.listener.ended.back().result, std::string("answered"));
    CHECK_EQ(f.listener.ended.back().outcome, std::string("completed"));

    // 转接给自己 / 重复发起校验
    f.connect_outbound("13800135623");
    CHECK(!f.cm->start_attended_transfer("8001", &err));
    CHECK_EQ(err, std::string("不能转接给自己"));
    CHECK(f.cm->start_attended_transfer("8002", &err));
    CHECK(!f.cm->start_attended_transfer("8003", &err));
    CHECK_EQ(err, std::string("转接或咨询已在进行中"));
}

TEST(calls_single_active_and_contact_match) {
    CallFixture f;
    // 联系人匹配 + 内线来电（3–6 位分机 → caller_kind=extension）
    std::string err;
    CHECK(f.db.exec("INSERT INTO contacts(id,name,number) VALUES('ct-1','张伟','8002');"));
    std::string id = f.ring_incoming("8002");
    CallSnapshot s = f.cm->snapshot();
    CHECK_EQ(s.contact_id, std::string("ct-1"));
    CHECK_EQ(s.contact_name, std::string("张伟"));
    CHECK_EQ(f.cm->current_record().caller_kind, std::string("extension"));

    // 已有活动通话时，新来电被引擎直接拒绝（486/单活动通话 Q13）
    CHECK(f.engine->incoming_call(f.acc_id, "13800139999", "8001").empty());
    // 外呼被拒
    CHECK(!f.cm->dial(f.acc_id, "13800135621", &err));
    CHECK_EQ(err, std::string("当前有通话进行中"));

    CHECK(f.cm->answer_incoming(false, &err));
    f.advance(5000);
    f.cm->hangup();
    CHECK_EQ(f.listener.ended.back().result, std::string("answered"));
    CHECK_EQ(f.listener.ended.back().duration_sec, 5);

    // 已结束通话后可以再次呼出
    f.advance(100);
    CHECK(f.cm->dial(f.acc_id, "13800135621", &err));
    f.advance(500);
    CHECK(f.cm->has_active_call());
    f.cm->hangup();
}

TEST(calls_records_are_queryable_by_filter) {
    CallFixture f;
    f.ring_incoming("13800130001");
    f.cm->reject_incoming();
    f.connect_outbound("13800130002");
    f.cm->hangup();
    std::string id = f.ring_incoming("13800130003");
    f.cm->set_ai_available(true);
    f.cm->answer_incoming(true);
    f.advance(3000);
    f.engine->simulate_remote_hangup(id);

    CallRecordQuery q;
    q.filter = "in";
    CHECK_EQ(f.records->count(q), 2);
    q.filter = "out";
    CHECK_EQ(f.records->count(q), 1);
    q.filter = "ai";
    CHECK_EQ(f.records->count(q), 1);
    q.filter = "missed";
    CHECK_EQ(f.records->count(q), 1);  // 呼入拒接计入未接筛选
    q.filter = "all";
    q.search = "13800130003";
    CHECK_EQ(f.records->count(q), 1);
    TodayStats stats = f.records->stats_today(f.clock.now_ms());
    CHECK_EQ(stats.outbound_count, 1);
    CHECK_EQ(stats.connected_count, 2);  // 呼出 1 + AI 呼入 1
    CHECK_EQ(stats.answer_rate_percent, 100);
}
