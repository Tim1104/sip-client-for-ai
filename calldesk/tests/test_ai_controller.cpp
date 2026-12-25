// SPDX-License-Identifier: GPL-3.0-or-later
// M4 测试：AI 控制器（接听后建连、Client Tools 分发与校验、告别语后 REFER/BYE、兜底与恢复、
// 6 s 无响应转人工、ws 断线/建连失败回退）
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "ai/ai_controller.h"
#include "ai/mock_ai_transport.h"
#include "calls/call_manager.h"
#include "contacts/contact_repository.h"
#include "core/time_util.h"
#include "records/call_record_repository.h"
#include "sip/account_repository.h"
#include "sip/mock_sip_engine.h"
#include "storage/database.h"
#include "storage/keychain.h"
#include "storage/settings.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::ai;
using namespace calldesk::sip;

namespace {

struct UiListener : CallManagerListener {
    std::vector<std::string> toasts;
    std::vector<CallRecord> ended;
    std::vector<CallSnapshot> changes;
    void on_call_changed(const CallSnapshot& s) override { changes.push_back(s); }
    void on_incoming_call(const CallSnapshot&) override {}
    void on_call_ended(const CallRecord& r, bool) override { ended.push_back(r); }
    void on_transfer_progress(TransferOutcome, int, const std::string&) override {}
    void on_toast(const std::string& msg, bool) override { toasts.push_back(msg); }
};

struct CtrlFixture {
    Database db;
    SettingsStore settings{db};
    MemoryKeychain kc;
    std::unique_ptr<MockSipEngine> engine;
    std::unique_ptr<AccountRepository> accounts;
    std::unique_ptr<CallRecordRepository> records;
    std::unique_ptr<ContactRepository> contacts;
    FakeClock clock;
    std::unique_ptr<CallManager> cm;
    std::unique_ptr<AiController> ctrl;
    UiListener ui;
    std::vector<MockAiTransport*> transports;
    bool transport_auto_open = true;
    std::string acc_id;

    CtrlFixture() {
        db.open(":memory:");
        db.migrate();
        settings.load();
        engine = std::make_unique<MockSipEngine>();
        accounts = std::make_unique<AccountRepository>(db, kc);
        records = std::make_unique<CallRecordRepository>(db);
        contacts = std::make_unique<ContactRepository>(db, &settings);
        cm = std::make_unique<CallManager>(*engine, *records, db, &settings, clock);
        cm->set_ai_available(true);
        ctrl = std::make_unique<AiController>(
            *cm, settings, kc, *contacts, clock, [this]() {
                auto t = std::make_unique<MockAiTransport>();
                t->auto_open = transport_auto_open;
                transports.push_back(t.get());
                return t;
            });
        ctrl->set_ui_listener(&ui);
        cm->set_listener(ctrl.get());
        CHECK(ctrl->set_api_key("sk-test-key"));

        Contact wang;
        wang.name = "王蕾";
        wang.number = "8002";
        wang.type = "colleague";
        wang.ext = "8002";
        wang.ai_handover = true;
        std::string err;
        CHECK(contacts->save(wang, &err));

        Account a;
        a.name = "上海 PBX 分机 8001";
        a.type = "pbx";
        a.display = "林晓雨";
        a.username = "8001";
        a.domain = "pbx.example.com";
        a.server = "sip:pbx.example.com:5060;transport=udp";
        accounts->save(a, "secret", &err);
        acc_id = a.id;
        engine->upsert_account(a, "secret");
        for (int i = 1; i <= 6; ++i) {
            clock.advance(50);
            cm->tick(clock.now_ms());
        }
        CHECK(engine->is_registered(acc_id));
    }

    void advance(int ms) {
        // 小步推进，避免跨过多个定时事件
        int left = ms;
        while (left > 0) {
            const int step = left > 20 ? 20 : left;
            clock.advance(step);
            cm->tick(clock.now_ms());
            ctrl->tick(clock.now_ms());
            left -= step;
        }
    }

    MockAiTransport* transport() {
        return transports.empty() ? nullptr : transports.back();
    }

    // 来电 → 自动 AI 接待 → 握手完成 → Active
    void start_ai_call(const std::string& from = "8002", bool expect_active = true) {
        const std::string id = engine->incoming_call(acc_id, from, "8001");
        CHECK(!id.empty());
        advance(40);
        CHECK(ctrl->ai_session_running());
        MockAiTransport* t = transport();
        CHECK(t != nullptr);
        if (!t) return;
        advance(100);
        t->server_send_rtvi(make_rtvi("bot-ready", "", Json::object()));
        advance(520);
        if (expect_active) CHECK(ctrl->session_active());
    }

    void send_tool(const std::string& name, const std::string& call_id, const Json& args) {
        Json data = Json::object();
        data["function_name"] = Json("ctool_" + name);
        data["tool_call_id"] = Json(call_id);
        data["args"] = args;
        MockAiTransport* t = transport();
        CHECK(t != nullptr);
        if (t) t->server_send_rtvi(make_rtvi("llm-function-call", "", data));
    }

    std::vector<Json> tool_results() {
        std::vector<Json> out;
        MockAiTransport* t = transport();
        if (!t) return out;
        for (const Json& rtvi : t->sent_rtvi()) {
            if (rtvi.at("type").str() != "llm-function-call-result") continue;
            out.push_back(rtvi.at("data").at("result"));
        }
        return out;
    }

    Json last_result() {
        auto r = tool_results();
        return r.empty() ? Json() : r.back();
    }
};

}  // namespace

TEST(ai_controller_transfer_to_human_full_flow) {
    CtrlFixture f;
    f.start_ai_call("8002");
    CHECK(f.cm->ws_connected());
    CHECK_EQ(f.cm->snapshot().ws_connected, true);
    CHECK(f.transport() != nullptr);

    // 客户音频仅在 Active 时上行
    std::vector<uint8_t> pcm(320, 0x11);
    CHECK(f.ctrl->push_customer_audio(pcm));

    f.send_tool("transfer_to_human", "call_1", Json::object());
    // 立即回传 accepted 结果并进入告别等待
    CHECK_EQ(f.ctrl->tool_result_count(), 1);
    const Json r = f.last_result();
    CHECK_EQ(r.at("status").str(), std::string("accepted"));
    CHECK_EQ(r.at("transfer_state").str(), std::string("waiting_for_audio"));
    CHECK(r.at("message").str().find("Give the caller a brief farewell") != std::string::npos);
    CHECK(f.ctrl->pending_transfer());
    CHECK_EQ(f.ctrl->pending_target(), std::string("8005"));
    // 记录口径：工具计数 + transfer_requested/trigger
    {
        const CallRecord rec = f.cm->current_record();
        CHECK(rec.transfer_requested);
        CHECK_EQ(rec.transfer_trigger, std::string("human"));
        CHECK_EQ(rec.transfer_method, std::string("refer"));
        CHECK(rec.tool_calls_json.find("\"transfer_to_human\":1") != std::string::npos);
    }
    // 告别语期间仍可继续上行音频？——告别期间不再发送（uplink_allowed=false）
    CHECK(!f.ctrl->push_customer_audio(pcm));
    // 重复调用 → ignored
    f.send_tool("transfer_to_human", "call_2", Json::object());
    CHECK_EQ(f.last_result().at("status").str(), std::string("ignored"));
    CHECK_EQ(f.last_result().at("reason").str(), std::string("farewell_action_already_requested"));

    // 2.0 s 无下行音频 → 兜底触发 REFER
    f.advance(1990);
    CHECK(f.cm->has_active_call());
    CHECK(f.ctrl->pending_transfer());
    f.advance(30);
    // Mock 引擎：202 Accepted(30ms) → NOTIFY(80ms)
    f.advance(60);
    f.advance(120);
    CHECK(!f.cm->has_active_call());
    CHECK(!f.ctrl->ai_session_running());
    CHECK_EQ(f.ui.ended.size(), static_cast<size_t>(1));
    if (!f.ui.ended.empty()) {
        const CallRecord& rec = f.ui.ended[0];
        CHECK_EQ(rec.result, std::string("transferred"));
        CHECK_EQ(rec.outcome, std::string("transferred"));
        CHECK_EQ(rec.end_reason, std::string("transferred"));
        CHECK_EQ(rec.transfer_target, std::string("8005"));
        CHECK_EQ(rec.transfer_trigger, std::string("human"));
        CHECK_EQ(rec.transfer_result, std::string("success"));
        CHECK_EQ(rec.transfer_attempts, 1);  // 仅实际发起的 1 次（ignored 的重复调用不计）
    }
}

TEST(ai_controller_transfer_to_contact_matching) {
    CtrlFixture f;
    f.start_ai_call("8002");

    // 缺参数
    f.send_tool("transfer_to_contact", "c1", Json::object());
    CHECK_EQ(f.last_result().at("status").str(), std::string("error"));
    CHECK_EQ(f.last_result().at("error").str(), std::string("Missing required argument: contact"));
    CHECK(!f.ctrl->pending_transfer());
    // 未开启 AI 转人工的分机 / 不存在的联系人 → NotAvailable（不泄露存在性）
    Json a = Json::object();
    a["contact"] = Json("8003");
    f.send_tool("transfer_to_contact", "c2", a);
    CHECK_EQ(f.last_result().at("error").str(),
             std::string("Contact not available for AI transfer: 8003"));
    a["contact"] = Json("李四");
    f.send_tool("transfer_to_contact", "c3", a);
    CHECK_EQ(f.last_result().at("error").str(),
             std::string("Contact not available for AI transfer: 李四"));

    // 姓名精确匹配 → 8002
    a["contact"] = Json("王蕾");
    f.send_tool("transfer_to_contact", "c4", a);
    CHECK_EQ(f.last_result().at("status").str(), std::string("accepted"));
    CHECK_EQ(f.ctrl->pending_target(), std::string("8002"));
    CHECK_EQ(f.cm->current_record().transfer_trigger, std::string("human"));
    CHECK(f.cm->current_record().tool_calls_json.find("\"transfer_to_contact\":4") !=
          std::string::npos);

    // 完成告别与转接
    f.advance(2050);
    f.advance(180);
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.ui.ended.size(), static_cast<size_t>(1));
    if (!f.ui.ended.empty()) {
        CHECK_EQ(f.ui.ended[0].result, std::string("transferred"));
        CHECK_EQ(f.ui.ended[0].transfer_target, std::string("8002"));
    }
}

TEST(ai_controller_transfer_to_contact_ambiguous) {
    CtrlFixture f;
    Contact w2;
    w2.name = "王小明";
    w2.number = "8007";
    w2.type = "colleague";
    w2.ext = "8007";
    w2.ai_handover = true;
    std::string err;
    CHECK(f.contacts->save(w2, &err));
    f.start_ai_call("8002");
    Json a = Json::object();
    a["contact"] = Json("王");
    f.send_tool("transfer_to_contact", "c1", a);
    const Json r = f.last_result();
    CHECK_EQ(r.at("status").str(), std::string("error"));
    CHECK_EQ(r.at("error").str(), std::string("Ambiguous contact: 王"));
    CHECK_EQ(r.at("candidates").size(), static_cast<size_t>(2));
    CHECK(!f.ctrl->pending_transfer());
    // 内置队列 8005 也可按名/按号转接
    a["contact"] = Json("客服二组");
    f.send_tool("transfer_to_contact", "c2", a);
    CHECK_EQ(f.last_result().at("status").str(), std::string("accepted"));
    CHECK_EQ(f.ctrl->pending_target(), std::string("8005"));
}

TEST(ai_controller_transfer_to_extension_validation_and_policy) {
    CtrlFixture f;
    f.start_ai_call("8002");
    Json a = Json::object();
    f.send_tool("transfer_to_extension", "e1", a);
    CHECK_EQ(f.last_result().at("error").str(), std::string("Missing required argument: extension"));
    a["extension"] = Json("80a");
    f.send_tool("transfer_to_extension", "e2", a);
    CHECK_EQ(f.last_result().at("error").str(), std::string("Extension must contain digits only"));
    a["extension"] = Json("12");
    f.send_tool("transfer_to_extension", "e3", a);
    CHECK_EQ(f.last_result().at("error").str(),
             std::string("Extension length must be between 3 and 6"));
    a["extension"] = Json("1234567");
    f.send_tool("transfer_to_extension", "e4", a);
    CHECK_EQ(f.last_result().at("error").str(),
             std::string("Extension length must be between 3 and 6"));

    // manifest 策略：黑名单区间
    TransferPolicy p;
    p.blocked.push_back("8001-8005");
    f.ctrl->set_transfer_policy(p);
    a["extension"] = Json("8003");
    f.send_tool("transfer_to_extension", "e5", a);
    CHECK_EQ(f.last_result().at("error").str(), std::string("Extension 8003 is blocked by policy"));
    // 白名单
    p.blocked.clear();
    p.allowed = {"8002", "8010-8020"};
    f.ctrl->set_transfer_policy(p);
    a["extension"] = Json("8009");
    f.send_tool("transfer_to_extension", "e6", a);
    CHECK_EQ(f.last_result().at("error").str(),
             std::string("Extension 8009 is not allowed by policy"));
    // 全部校验通过 → accepted，记录 trigger=extension
    a["extension"] = Json("8015");
    f.send_tool("transfer_to_extension", "e7", a);
    CHECK_EQ(f.last_result().at("status").str(), std::string("accepted"));
    CHECK_EQ(f.ctrl->pending_target(), std::string("8015"));
    CHECK_EQ(f.cm->current_record().transfer_trigger, std::string("extension"));
    CHECK_EQ(f.cm->current_record().tool_calls_json.find("\"transfer_to_extension\":7") !=
                 std::string::npos,
             true);
    f.advance(2050);
    f.advance(180);
    CHECK(!f.cm->has_active_call());
    if (!f.ui.ended.empty()) {
        CHECK_EQ(f.ui.ended[0].transfer_trigger, std::string("extension"));
        CHECK_EQ(f.ui.ended[0].transfer_target, std::string("8015"));
    }
}

TEST(ai_controller_hang_up_call) {
    CtrlFixture f;
    f.start_ai_call("8002");
    // 未知工具 → error 结果，不进入告别流程
    f.send_tool("nonexistent_tool", "h0", Json::object());
    CHECK_EQ(f.last_result().at("error").str(),
             std::string("Unknown client tool function: ctool_nonexistent_tool"));
    CHECK(!f.ctrl->pending_transfer());
    CHECK(!f.cm->current_record().transfer_requested);
    CHECK(f.ctrl->pending_target().empty());
    f.send_tool("hang_up_call", "h1", Json::object());
    CHECK_EQ(f.last_result().at("status").str(), std::string("accepted"));
    CHECK(!f.ctrl->pending_transfer());
    // 告别语播完（bot-stopped-speaking 后 600ms 静默）→ BYE
    MockAiTransport* t = f.transport();
    f.advance(500);
    CHECK(t != nullptr);
    if (t) t->server_send_audio(std::vector<uint8_t>(320, 0));
    f.advance(100);
    if (t) t->server_send_type("bot-stopped-speaking");
    f.advance(590);
    CHECK(f.cm->has_active_call());
    f.advance(20);
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.ui.ended.size(), static_cast<size_t>(1));
    if (!f.ui.ended.empty()) {
        const CallRecord& rec = f.ui.ended[0];
        CHECK_EQ(rec.result, std::string("ai_done"));
        CHECK_EQ(rec.end_reason, std::string("ai_hangup"));
        CHECK_EQ(rec.outcome, std::string("completed"));
    }
}

TEST(ai_controller_transfer_failure_backs_off_to_fallback_and_resumes_ai) {
    CtrlFixture f;
    f.settings.set("ai.handover_target", Json(std::string("8005")));
    f.settings.set("ai.handover_fallback", Json(std::string("13800176600")));
    f.engine->config().transfer_fail = true;
    f.engine->config().transfer_fail_code = 486;
    f.start_ai_call("8002");

    f.send_tool("transfer_to_human", "call_1", Json::object());
    CHECK_EQ(f.last_result().at("status").str(), std::string("accepted"));
    f.advance(2050);
    // 首次 REFER 8005 → 486 失败 → 尝试兜底号码
    f.advance(100);
    CHECK(f.cm->current_record().transfer_attempts >= 1);
    f.advance(100);
    // 兜底也失败 → 恢复 AI 并回传 error 结果
    const Json r = f.last_result();
    CHECK_EQ(r.at("status").str(), std::string("error"));
    CHECK_EQ(r.at("error").str(), std::string("transfer_failed"));
    CHECK_EQ(r.at("sip_code").as_int(), 486);
    CHECK(f.cm->has_active_call());
    CHECK(f.ctrl->session_active());
    CHECK_EQ(f.cm->current_record().transfer_result, std::string("failed"));
    CHECK_EQ(f.cm->current_record().transfer_attempts, 2);
    bool has_resume_toast = false;
    for (const auto& tt : f.ui.toasts) {
        if (tt.find("已恢复 AI 接待") != std::string::npos) has_resume_toast = true;
    }
    CHECK(has_resume_toast);
    // 恢复后仍可继续上行音频
    std::vector<uint8_t> pcm(320, 0x22);
    CHECK(f.ctrl->push_customer_audio(pcm));
}

TEST(ai_controller_timeout_to_human_after_6s) {
    CtrlFixture f;
    f.start_ai_call("8002");
    MockAiTransport* t = f.transport();
    CHECK(t != nullptr);
    if (t) t->server_send_type("user-stopped-speaking");  // 启动 6 s 无响应计时
    f.advance(5900);
    CHECK(f.cm->has_active_call());
    CHECK(!f.ctrl->pending_transfer());
    f.advance(200);
    // 本地判定 AI 超时 → 转人工目标 8005
    CHECK(f.ctrl->pending_transfer());
    CHECK_EQ(f.ctrl->pending_target(), std::string("8005"));
    CHECK_EQ(f.cm->current_record().transfer_trigger, std::string("human"));
    CHECK(f.cm->current_record().transfer_requested);
    f.advance(200);
    CHECK(!f.cm->has_active_call());
    if (!f.ui.ended.empty()) {
        CHECK_EQ(f.ui.ended[0].result, std::string("transferred"));
        CHECK_EQ(f.ui.ended[0].transfer_target, std::string("8005"));
    }
}

TEST(ai_controller_backend_disconnect_after_retries) {
    CtrlFixture f;
    f.start_ai_call("8002");
    MockAiTransport* t = f.transport();
    CHECK(t != nullptr);
    if (!t) return;
    t->server_close(1006, "drop");
    CHECK(f.cm->has_active_call());
    // 1 s 后重连并在握手阶段再次失败
    f.advance(1000);
    f.transport()->server_close(1006, "reset");
    f.advance(2000);
    f.transport()->server_close(1006, "reset");
    f.advance(4000);
    f.transport()->server_close(1006, "reset");
    // 重连耗尽 → backend_disconnected → 立即结束通话
    CHECK(!f.cm->has_active_call());
    CHECK_EQ(f.ui.ended.size(), static_cast<size_t>(1));
    if (!f.ui.ended.empty()) {
        const CallRecord& rec = f.ui.ended[0];
        CHECK_EQ(rec.end_reason, std::string("backend_disconnected"));
        CHECK_EQ(rec.outcome, std::string("failed"));
        CHECK_EQ(rec.result, std::string("failed"));
        CHECK_EQ(rec.failure_stage, std::string("in_call"));
    }
}

TEST(ai_controller_connect_failure_redirects_or_ends) {
    // 1) 有转人工目标 → 建连失败转人工（REFER 8005）
    {
        CtrlFixture f;
        f.transport_auto_open = false;
        f.start_ai_call("8002", false);
        CHECK(f.ctrl->ai_session_running());
        CHECK(!f.ctrl->session_active());
        f.advance(30100);  // 30 s 建连超时 → connect_failed
        f.advance(300);
        CHECK(!f.cm->has_active_call());
        if (!f.ui.ended.empty()) {
            CHECK_EQ(f.ui.ended[0].result, std::string("transferred"));
            CHECK_EQ(f.ui.ended[0].transfer_target, std::string("8005"));
        }
    }
    // 2) 无任何目标 → ai_unavailable_no_target（rejected）
    {
        CtrlFixture f;
        f.transport_auto_open = false;
        f.settings.set("ai.handover_target", Json(std::string("")));
        f.settings.set("ai.handover_fallback", Json(std::string("")));
        f.start_ai_call("8002", false);
        f.advance(30100);
        f.advance(100);
        CHECK(!f.cm->has_active_call());
        CHECK_EQ(f.ui.ended.size(), static_cast<size_t>(1));
        if (!f.ui.ended.empty()) {
            const CallRecord& rec = f.ui.ended[0];
            CHECK_EQ(rec.end_reason, std::string("ai_unavailable_no_target"));
            CHECK_EQ(rec.outcome, std::string("rejected"));
            CHECK_EQ(rec.result, std::string("rejected"));
        }
    }
}

TEST(ai_controller_human_takeover_and_manual_transfer) {
    {
        CtrlFixture f;
        f.start_ai_call("8002");
        CHECK(f.ctrl->session_active());
        CHECK(f.ctrl->take_over_by_human());
        // PRD 6.2：人工接管后 AI 保持连接用于实时转写（ws 不断、不重建）
        CHECK(f.ctrl->ai_session_running());
        CHECK(f.ctrl->session_active());
        CHECK(f.cm->ws_connected());
        CHECK(!f.cm->snapshot().ai_active);
        CHECK(f.cm->has_active_call());
        CHECK_EQ(f.ctrl->session_state(), calldesk::ai::AiSessionState::Active);
        CHECK_EQ(f.ctrl->last_error(), std::string(""));
        // 人工接管期间仍上行客户音频用于转写
        std::vector<uint8_t> pcm(320, 0x33);
        CHECK(f.ctrl->push_customer_audio(pcm));
        // 再切回 AI 接管：不重建连接
        CHECK(f.ctrl->start_ai_on_current_call());
        CHECK(f.cm->ai_active());
        CHECK(f.ctrl->ai_session_running());
        // 人工挂断 → 正常结束
        CHECK(f.cm->hangup());
        f.advance(60);
        CHECK(!f.cm->has_active_call());
        if (!f.ui.ended.empty()) CHECK_EQ(f.ui.ended[0].end_reason, std::string("caller_hangup"));
    }
    {
        CtrlFixture f;
        f.start_ai_call("8002");
        std::string err;
        CHECK(f.ctrl->request_human_transfer("human", &err));
        f.advance(200);
        CHECK(!f.cm->has_active_call());
        if (!f.ui.ended.empty()) {
            CHECK_EQ(f.ui.ended[0].result, std::string("transferred"));
            CHECK_EQ(f.ui.ended[0].transfer_target, std::string("8005"));
        }
        // 无可用目标
        CtrlFixture g;
        g.settings.set("ai.handover_target", Json(std::string("")));
        g.settings.set("ai.handover_fallback", Json(std::string("")));
        g.start_ai_call("8002");
        err.clear();
        CHECK(!g.ctrl->request_human_transfer("human", &err));
        CHECK(!err.empty());
    }
}

TEST(ai_controller_downlink_audio_gating_and_barge_flush) {
    CtrlFixture f;
    f.start_ai_call("8002");
    CHECK(f.ctrl->session_active());
    MockAiTransport* t = f.transport();
    CHECK(t != nullptr);
    if (!t) return;

    std::vector<int> got_sizes;
    int flushes = 0;
    f.ctrl->set_downlink_audio_callback(
        [&](const std::vector<uint8_t>& pcm, int, int) { got_sizes.push_back(static_cast<int>(pcm.size())); });
    f.ctrl->set_audio_flush_callback([&]() { ++flushes; });

    // AI 接管中：下行 TTS 透传给媒体层注入远端
    t->server_send_audio(std::vector<uint8_t>(320, 1), 8000);
    CHECK_EQ(got_sizes.size(), 1u);
    if (!got_sizes.empty()) CHECK_EQ(got_sizes[0], 320);

    // 服务端 VAD 打断（user-started-speaking）：停止下发 + 清队列；新一轮响应开始后恢复
    t->server_send_type("user-started-speaking");
    CHECK(!f.ctrl->downlink_allowed());
    CHECK_EQ(flushes, 1);
    t->server_send_audio(std::vector<uint8_t>(320, 2), 8000);
    CHECK_EQ(got_sizes.size(), 1u);
    t->server_send_type("bot-llm-started");
    CHECK(f.ctrl->downlink_allowed());
    t->server_send_audio(std::vector<uint8_t>(640, 3), 8000);
    CHECK_EQ(got_sizes.size(), 2u);
    if (got_sizes.size() >= 2) CHECK_EQ(got_sizes[1], 640);

    // 人工接管：AI 保持连接仅做转写，但下行音频不再下发给客户
    CHECK(f.ctrl->take_over_by_human());
    CHECK_EQ(flushes, 2);
    t->server_send_audio(std::vector<uint8_t>(320, 4), 8000);
    CHECK_EQ(got_sizes.size(), 2u);

    // 切回 AI 接管后恢复下发；本地「打断播报」同样清队列并门控
    CHECK(f.ctrl->start_ai_on_current_call());
    CHECK(f.cm->ai_active());
    t->server_send_audio(std::vector<uint8_t>(320, 5), 8000);
    CHECK_EQ(got_sizes.size(), 3u);
    f.ctrl->cancel_response();
    CHECK(!f.ctrl->downlink_allowed());
    CHECK_EQ(flushes, 3);
    t->server_send_audio(std::vector<uint8_t>(320, 6), 8000);
    CHECK_EQ(got_sizes.size(), 3u);

    CHECK(f.cm->hangup());
    f.advance(60);
}
