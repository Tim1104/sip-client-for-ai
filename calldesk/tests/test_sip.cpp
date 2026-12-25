// SPDX-License-Identifier: GPL-3.0-or-later
// M1 测试：账号校验 / URI / SRV 与出站代理 / 注册状态机 / 账号仓库 / Mock SIP 全流程
#include <cstdio>
#include <string>

#include "sip/account_repository.h"
#include "sip/account_rules.h"
#include "sip/mock_sip_engine.h"
#include "sip/registration.h"
#include "storage/database.h"
#include "storage/keychain.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::sip;

namespace {

Account make_account(const std::string& id = "acc_1") {
    Account a;
    a.id = id;
    a.name = "上海 PBX 分机 8001";
    a.type = "pbx";
    a.display = "林晓雨";
    a.username = "8001";
    a.domain = "pbx.yunqi.example.com";
    a.server = "sip:pbx.yunqi.example.com:5060;transport=udp";
    a.prefix = "9";
    a.reg_expires = 300;
    a.keepalive = 30;
    return a;
}

struct RecordingListener : SipEventListener {
    std::vector<RegState> reg_states;
    std::vector<CallInfo> incoming;
    std::vector<std::pair<std::string, CallState>> states;
    std::vector<std::pair<TransferOutcome, int>> transfers;
    std::vector<CallState> consults;
    void on_registration_changed(const std::string&, const RegRuntime& rt) override {
        reg_states.push_back(rt.state);
    }
    void on_incoming_call(const CallInfo& call) override { incoming.push_back(call); }
    void on_call_state_changed(const CallInfo& call) override {
        states.emplace_back(call.call_id, call.state);
    }
    void on_transfer_progress(const std::string&, TransferOutcome outcome, int code,
                              const std::string&) override {
        transfers.emplace_back(outcome, code);
    }
    void on_consult_state_changed(const std::string&, CallState state, int) override {
        consults.push_back(state);
    }
};

}  // namespace

TEST(sip_uri_parsing) {
    SipUri u = parse_uri("sip:pbx.example.com:5060;transport=tcp");
    CHECK(u.valid);
    CHECK_EQ(u.host, std::string("pbx.example.com"));
    CHECK_EQ(u.port, 5060);
    CHECK_EQ(u.transport, std::string("tcp"));
    SipUri tls = parse_uri("sips:pbx.example.com");
    CHECK(tls.valid);
    CHECK_EQ(tls.scheme, std::string("sips"));
    CHECK_EQ(tls.port, 0);
    SipUri stun = parse_uri("stun:stun.l.google.com:19302");
    CHECK(stun.valid);
    CHECK_EQ(stun.scheme, std::string("stun"));
    SipUri bad = parse_uri("pbx.example.com");
    CHECK(!bad.valid);
    SipUri bad_port = parse_uri("sip:pbx.example.com:70000");
    CHECK(!bad_port.valid);
    SipUri bad_transport = parse_uri("sip:pbx.example.com;transport=quic");
    CHECK(!bad_transport.valid);
}

TEST(account_validation_rules) {
    Account ok = make_account();
    CHECK(validate_account(ok).ok);
    Account no_name = ok;
    no_name.name = "  ";
    CHECK(!validate_account(no_name).ok);
    Account bad_exp = ok;
    bad_exp.reg_expires = 30;
    CHECK(!validate_account(bad_exp).ok);
    Account bad_keep = ok;
    bad_keep.keepalive = 5;
    CHECK(!validate_account(bad_keep).ok);
    Account bad_server = ok;
    bad_server.server = "pbx.example.com";
    CHECK(!validate_account(bad_server).ok);
    Account bad_stun = ok;
    bad_stun.stun = "8.8.8.8";
    CHECK(!validate_account(bad_stun).ok);
    Account bad_conc = ok;
    bad_conc.max_concurrency = 3;
    CHECK(!validate_account(bad_conc).ok);
    Account bad_ob = ok;
    bad_ob.ob_on = true;
    bad_ob.ob_proxy = "";
    CHECK(!validate_account(bad_ob).ok);
    Account good_ob = ok;
    good_ob.ob_on = true;
    good_ob.ob_proxy = "sip:proxy.example.com:5070;transport=tcp";
    good_ob.ob_auth = ProxyAuth::Separate;
    CHECK(!validate_account(good_ob).ok);  // 单独代理账号缺用户名
    good_ob.ob_username = "proxyuser";
    CHECK(validate_account(good_ob).ok);
}

TEST(srv_query_and_rfc3263_selection) {
    CHECK_EQ(srv_query_name("", "yunqi.example.com", Transport::Udp),
             std::string("_sip._udp.yunqi.example.com"));
    CHECK_EQ(srv_query_name("", "yunqi.example.com", Transport::Tcp),
             std::string("_sip._tcp.yunqi.example.com"));
    CHECK_EQ(srv_query_name("", "yunqi.example.com", Transport::Tls),
             std::string("_sips._tcp.yunqi.example.com"));
    CHECK_EQ(srv_query_name("yunqi.example.com", "ignored.example.com", Transport::Udp),
             std::string("_sip._udp.yunqi.example.com"));
    CHECK_EQ(srv_query_name("_sips._tcp.yunqi.example.com", "", Transport::Udp),
             std::string("_sips._tcp.yunqi.example.com"));

    std::vector<SrvRecord> recs = {
        {20, 10, 5062, "c.example.com"},
        {10, 40, 5060, "a.example.com"},
        {10, 60, 5061, "b.example.com"},
    };
    // rand01 = 0 → 选同优先级第一项（weight 60 的 b）；再 0 → 剩余的 a？
    auto ordered = order_srv_records(recs, []() { return 0.0; });
    CHECK_EQ(ordered.size(), 3u);
    CHECK_EQ(ordered[0].priority, 10);
    CHECK_EQ(ordered[0].target, std::string("a.example.com"));  // pick < acc 从第一项起
    CHECK_EQ(ordered[2].priority, 20);                          // 高优先级数值最后
    // rand01 = 0.99 → 落在最高权重（b）
    auto ordered2 = order_srv_records(recs, []() { return 0.99; });
    CHECK_EQ(ordered2[0].target, std::string("b.example.com"));
    CHECK_EQ(ordered2[1].target, std::string("a.example.com"));
}

TEST(registration_state_machine) {
    RegistrationMachine m("acc_1", 300, 30);
    int64_t now = 1000;
    CHECK(m.runtime().state == RegState::Disabled);
    m.enable(now);
    CHECK(m.runtime().state == RegState::Registering);
    auto a = m.poll(now);
    CHECK(a.kind == RegistrationAction::Kind::SendRegister);
    CHECK(!a.with_auth);
    // 401 → 鉴权重试
    m.on_register_response(now, 401, 20);
    auto a2 = m.poll(now);
    CHECK(a2.kind == RegistrationAction::Kind::SendRegister);
    CHECK(a2.with_auth);
    m.on_register_response(now, 200, 25);
    CHECK(m.runtime().state == RegState::Registered);
    CHECK_EQ(m.runtime().last_rtt_ms, 25);
    CHECK(m.re_register_at_ms() > now);
    // 到期前自动重新注册
    now = m.re_register_at_ms();
    auto a3 = m.poll(now);
    CHECK(a3.kind == RegistrationAction::Kind::SendRegister);

    // 失败退避 5 → 10 → 20 … 封顶 60
    RegistrationMachine f("acc_2", 300, 30);
    int64_t t = 0;
    f.enable(t);
    f.poll(t);
    for (int i = 0; i < 6; ++i) {
        f.on_register_response(t, 500, 10);
        CHECK(f.runtime().state == RegState::Failed);
        int64_t next = f.next_action_at_ms();
        const int expected[] = {5000, 10000, 20000, 40000, 60000, 60000};
        CHECK_EQ(next - t, static_cast<int64_t>(expected[i]));
        t = next;
        auto retry = f.poll(t);
        CHECK(retry.kind == RegistrationAction::Kind::SendRegister);
    }
    // 423 Min-Expires 调整
    RegistrationMachine m423("acc_3", 300, 30);
    m423.enable(0);
    m423.poll(0);
    m423.on_register_response(0, 423, 10, 120);
    CHECK_EQ(m423.runtime().expires, 120);
    auto r = m423.poll(0);
    CHECK(r.kind == RegistrationAction::Kind::SendRegister);
    CHECK_EQ(r.expires, 120);
    // 禁用
    m423.disable(0);
    CHECK(m423.runtime().state == RegState::Disabled);
    CHECK(m423.poll(1000000).kind == RegistrationAction::Kind::None);
}

TEST(account_repository_crud_and_default) {
    Database db;
    CHECK(db.open(":memory:"));
    CHECK(db.migrate());
    MemoryKeychain kc;
    AccountRepository repo(db, kc);
    Account a1 = make_account();
    std::string err;
    CHECK(repo.save(a1, "secret-pass-1", &err));
    CHECK_EQ(a1.id, std::string("acc_1"));
    CHECK(a1.is_default_outbound);  // 首条自动默认
    CHECK_EQ(repo.default_outbound_id(), std::string("acc_1"));

    Account a2 = make_account();
    a2.id.clear();
    a2.name = "400 运营商 Trunk A";
    a2.type = "trunk";
    a2.username = "4008001234";
    a2.domain = "trunk.example.com";
    a2.server = "sip:trunk.example.com:5060";
    a2.prefix = "";
    CHECK(repo.save(a2, "secret-pass-2", &err));
    CHECK_EQ(a2.id, std::string("acc_2"));
    CHECK(!a2.is_default_outbound);

    // 密码只进钥匙串
    std::string pw;
    CHECK(repo.password("acc_1", pw));
    CHECK_EQ(pw, std::string("secret-pass-1"));
    auto rows = db.query_rows("SELECT secret_ref FROM accounts WHERE id='acc_1';");
    CHECK_EQ(rows[0][0].as_text(), std::string("keychain://sip.acc_1"));

    // 默认线路不可删
    CHECK(!repo.remove("acc_1", &err));
    CHECK(err.find("默认外呼线路") != std::string::npos);
    CHECK(repo.set_default_outbound("acc_2", &err));
    CHECK_EQ(repo.default_outbound_id(), std::string("acc_2"));
    CHECK(repo.remove("acc_1", &err));
    CHECK(repo.list_all().size() == 1u);

    // 更新不丢密码；读取时字段完整回填
    Account a2_loaded;
    CHECK(repo.get("acc_2", a2_loaded));
    a2_loaded.prefix = "0";
    a2_loaded.max_concurrency = 4;
    a2_loaded.srtp = SrtpMode::Mandatory;
    a2_loaded.ob_on = true;
    a2_loaded.ob_proxy = "sip:proxy.example.com:5070";
    CHECK(repo.save(a2_loaded, "", &err));
    Account again;
    CHECK(repo.get("acc_2", again));
    CHECK_EQ(again.prefix, std::string("0"));
    CHECK_EQ(again.max_concurrency, 4);
    CHECK(again.srtp == SrtpMode::Mandatory);
    CHECK(again.ob_on);
    CHECK(repo.password("acc_2", pw));
    CHECK_EQ(pw, std::string("secret-pass-2"));
}

TEST(mock_register_flow_401_then_200_and_unregister) {
    MockSipEngine engine;
    RecordingListener listener;
    engine.set_listener(&listener);
    engine.tick(1000);
    Account a = make_account();
    CHECK(engine.upsert_account(a, "pw"));
    // 第一次 REGISTER 401 → 鉴权重发 → 200（AC 6.8-1）
    engine.tick(1020);
    engine.tick(1040);
    CHECK(engine.is_registered("acc_1"));
    const auto& log = engine.register_log();
    CHECK_EQ(log.size(), 2u);
    CHECK_EQ(log[0].code, 401);
    CHECK(!log[0].with_auth);
    CHECK_EQ(log[1].code, 200);
    CHECK(log[1].with_auth);
    CHECK_EQ(log[1].expires, 300);
    CHECK_EQ(log[0].target_host, std::string("pbx.yunqi.example.com"));
    CHECK_EQ(log[0].target_port, 5060);
    CHECK(engine.registration("acc_1").state == RegState::Registered);
    // 关闭启用开关 → 注销 Expires: 0（AC 6.8-4）
    engine.set_account_enabled("acc_1", false);
    CHECK(!engine.is_registered("acc_1"));
    CHECK(engine.registration("acc_1").state == RegState::Disabled);
    CHECK_EQ(engine.register_log().back().expires, 0);
    // 重新启用恢复
    engine.set_account_enabled("acc_1", true);
    engine.tick(1100);
    engine.tick(1120);
    CHECK(engine.is_registered("acc_1"));
}

TEST(mock_register_failure_backoff_and_test_connection) {
    MockSipConfig cfg;
    cfg.reg_fail_times = 2;
    cfg.register_fail_code_custom = 500;
    MockSipEngine engine(cfg);
    RecordingListener listener;
    engine.set_listener(&listener);
    engine.tick(0);
    Account a = make_account();
    engine.upsert_account(a, "pw");
    engine.tick(20);   // 401
    engine.tick(40);   // 500 (#1)
    CHECK(engine.registration("acc_1").state == RegState::Failed);
    CHECK_EQ(engine.registration("acc_1").code, 500);
    engine.tick(40 + 5000);          // 退避 5s 后发起 REGISTER
    engine.tick(40 + 5000 + 20);     // 500 (#2)
    CHECK(engine.registration("acc_1").state == RegState::Failed);
    engine.tick(40 + 5000 + 20 + 10000);       // 退避 10s 后发起 REGISTER
    engine.tick(40 + 5000 + 20 + 10000 + 20);  // 200 OK
    CHECK(engine.is_registered("acc_1"));

    // 连接测试结果（含 SIP 状态码与往返）
    MockSipEngine ok_engine;
    ok_engine.tick(0);
    ok_engine.upsert_account(a, "pw");
    TestResult r = ok_engine.test_connection("acc_1");
    CHECK(r.ok);
    CHECK_EQ(r.sip_code, 200);
    CHECK(r.rtt_ms > 0);
    CHECK(r.message.find("连接测试通过：REGISTER 200 OK") != std::string::npos);

    MockSipConfig fail_cfg;
    fail_cfg.reg_fail_code = 403;
    MockSipEngine fail_engine(fail_cfg);
    fail_engine.tick(0);
    fail_engine.upsert_account(a, "pw");
    TestResult rf = fail_engine.test_connection("acc_1");
    CHECK(!rf.ok);
    CHECK_EQ(rf.sip_code, 403);
    CHECK(rf.message.find("SIP 403") != std::string::npos);
}

TEST(srv_selection_and_outbound_proxy_routing) {
    // T17：SRV 按优先级选择；无 SRV 回退 A；仅 SRV 失败
    MockSipEngine engine;
    engine.tick(0);
    Account a = make_account();
    a.srv_on = true;
    a.srv_mode = SipMode::PreferSrv;
    engine.set_srv_records("_sip._udp.pbx.yunqi.example.com",
                           {{20, 0, 5062, "backup.example.com"},
                            {10, 0, 5061, "primary.example.com"}});
    engine.upsert_account(a, "pw");
    engine.tick(20);
    engine.tick(40);
    CHECK(engine.is_registered("acc_1"));
    CHECK_EQ(engine.register_log()[0].target_host, std::string("primary.example.com"));
    CHECK_EQ(engine.register_log()[0].target_port, 5061);

    // 无 SRV → 回退 A 记录
    MockSipEngine engine2;
    engine2.tick(0);
    engine2.set_a_record("pbx.yunqi.example.com", "10.0.0.8");
    engine2.upsert_account(a, "pw");
    engine2.tick(20);
    engine2.tick(40);
    CHECK(engine2.is_registered("acc_1"));
    CHECK_EQ(engine2.register_log()[0].target_host, std::string("10.0.0.8"));

    // 仅 SRV 且无记录 → 失败（SIP_DNS_SRV_FAILED）
    MockSipEngine engine3;
    engine3.tick(0);
    Account only = a;
    only.srv_mode = SipMode::SrvOnly;
    engine3.upsert_account(only, "pw");
    engine3.tick(20);
    CHECK(!engine3.is_registered("acc_1"));
    CHECK(engine3.registration("acc_1").state == RegState::Failed);
    TestResult tr = engine3.test_connection("acc_1");
    CHECK(!tr.ok);
    CHECK_EQ(tr.error_code, std::string("SIP_DNS_SRV_FAILED"));

    // T18：Outbound Proxy 开启 → 所有信令目标为代理
    MockSipEngine engine4;
    engine4.tick(0);
    Account proxied = make_account();
    proxied.ob_on = true;
    proxied.ob_proxy = "sip:proxy.yunqi.example.com:5070;transport=tcp";
    proxied.ob_media = ProxyMedia::SipRtp;
    engine4.upsert_account(proxied, "pw");
    engine4.tick(20);
    engine4.tick(40);
    CHECK(engine4.is_registered("acc_1"));
    CHECK_EQ(engine4.register_log()[0].target_host, std::string("proxy.yunqi.example.com"));
    CHECK_EQ(engine4.register_log()[0].target_port, 5070);
    CHECK(engine4.route_for_test("acc_1").via_proxy);
    // 外呼也走代理
    std::string err;
    engine4.dial("acc_1", "13800135621", &err);
    CHECK(err.empty());
    CHECK_EQ(engine4.last_dial_route().host, std::string("proxy.yunqi.example.com"));
    CHECK_EQ(engine4.last_dial_route().port, 5070);
}

TEST(dial_and_prefix_route) {
    MockSipEngine engine;
    RecordingListener listener;
    engine.set_listener(&listener);
    engine.tick(0);
    Account a = make_account();
    engine.upsert_account(a, "pw");
    std::string err;
    // 未注册不可呼叫（T02）
    CHECK(engine.dial("acc_1", "13800135621", &err).empty());
    CHECK(err.find("线路未注册") != std::string::npos);
    engine.tick(20);
    engine.tick(40);
    // 空号码不发起呼叫
    err.clear();
    CHECK(engine.dial("acc_1", "", &err).empty());
    CHECK(!err.empty());
    // 手机号带前缀 9
    std::string call_id = engine.dial("acc_1", "13800135621", &err);
    CHECK(!call_id.empty());
    CHECK(call_id.rfind("c-", 0) == 0);
    CHECK_EQ(call_id.size(), 10u);
    CHECK(engine.call(call_id)->peer_number == "913800135621");
    // 分机不加前缀
    std::string ext_call = engine.dial("acc_1", "8002", &err);
    CHECK(!ext_call.empty());
    CHECK_EQ(engine.call(ext_call)->peer_number, std::string("8002"));
}

TEST(call_flow_incoming_answer_reject_and_hold) {
    MockSipEngine engine;
    RecordingListener listener;
    engine.set_listener(&listener);
    engine.tick(0);
    Account a = make_account();
    engine.upsert_account(a, "pw");
    engine.tick(20);
    engine.tick(40);

    std::string cid = engine.incoming_call("acc_1", "13800135621", "8001");
    CHECK(!cid.empty());
    CHECK_EQ(listener.incoming.size(), 1u);
    CHECK(listener.incoming[0].state == CallState::Incoming);
    // 并发 1 路：第二个来电返回空（486）
    CHECK(engine.incoming_call("acc_1", "13900139000", "8001").empty());

    // 接听 → 保持 → 恢复（AC 6.2 保持）
    CHECK(engine.answer(cid));
    CHECK(engine.call(cid)->state == CallState::Connected);
    CHECK(engine.set_hold(cid, true));
    CHECK(engine.call(cid)->state == CallState::Held);
    CHECK(engine.set_hold(cid, false));
    CHECK(engine.call(cid)->state == CallState::Connected);
    CHECK(engine.set_mute(cid, true));
    CHECK(engine.call(cid)->muted);
    // 对端挂断
    CHECK(engine.simulate_remote_hangup(cid));
    CHECK(engine.call(cid)->state == CallState::Ended);
    CHECK_EQ(engine.call(cid)->end_reason, std::string("caller_hangup"));

    // 拒接
    std::string cid2 = engine.incoming_call("acc_1", "13900139000", "8001");
    CHECK(!cid2.empty());
    CHECK(engine.reject(cid2));
    CHECK(engine.call(cid2)->state == CallState::Ended);
    CHECK_EQ(engine.call(cid2)->sip_final_status, 603);
    CHECK_EQ(engine.active_call_count(), 0);
}

TEST(blind_transfer_success_and_failure) {
    MockSipEngine engine;
    RecordingListener listener;
    engine.set_listener(&listener);
    engine.tick(1000);
    Account a = make_account();
    engine.upsert_account(a, "pw");
    engine.tick(1020);
    engine.tick(1040);
    std::string cid = engine.incoming_call("acc_1", "13800135621", "8001");
    engine.answer(cid);

    // 盲转成功：202 → NOTIFY 成功 → ENDED transferred
    CHECK(engine.blind_transfer(cid, "8005"));
    CHECK(engine.call(cid)->state == CallState::Transferring);
    engine.tick(1070);  // 202 accepted
    CHECK(!listener.transfers.empty());
    CHECK(listener.transfers[0].first == TransferOutcome::InProgress);
    CHECK_EQ(listener.transfers[0].second, 202);
    engine.tick(1150);  // NOTIFY 成功
    CHECK(listener.transfers.back().first == TransferOutcome::Succeeded);
    CHECK(engine.call(cid)->state == CallState::Ended);
    CHECK_EQ(engine.call(cid)->end_reason, std::string("transferred"));

    // 盲转失败：恢复原通话
    std::string cid2 = engine.incoming_call("acc_1", "13800135621", "8001");
    engine.answer(cid2);
    engine.config().transfer_fail = true;
    engine.config().transfer_fail_code = 486;
    CHECK(engine.blind_transfer(cid2, "8002"));
    int64_t t = engine.now_ms();
    engine.tick(t + 30);
    engine.tick(t + 30 + 80);
    CHECK(listener.transfers.back().first == TransferOutcome::Failed);
    CHECK_EQ(listener.transfers.back().second, 486);
    CHECK(engine.call(cid2)->state == CallState::Connected);
}

TEST(attended_transfer_flow) {
    MockSipEngine engine;
    RecordingListener listener;
    engine.set_listener(&listener);
    engine.tick(0);
    Account a = make_account();
    engine.upsert_account(a, "pw");
    engine.tick(20);
    engine.tick(40);
    std::string cid = engine.incoming_call("acc_1", "13800135621", "8001");
    engine.answer(cid);
    std::string err;
    CHECK(engine.start_attended_transfer(cid, "8003", &err));
    CHECK(engine.call(cid)->state == CallState::Held);
    int64_t t0 = engine.now_ms();
    engine.tick(t0 + 100);  // consult ringing
    engine.tick(t0 + 220);  // consult connected
    bool connected = false;
    for (auto s : listener.consults) {
        if (s == CallState::Connected) connected = true;
    }
    CHECK(connected);
    CHECK(engine.complete_attended_transfer(cid));
    CHECK(engine.call(cid)->state == CallState::Transferring);
    t0 = engine.now_ms();
    engine.tick(t0 + 30);
    engine.tick(t0 + 110);
    CHECK(engine.call(cid)->state == CallState::Ended);
    CHECK_EQ(engine.call(cid)->end_reason, std::string("transferred"));

    // 取消咨询：恢复原通话
    std::string cid2 = engine.incoming_call("acc_1", "13800135621", "8001");
    engine.answer(cid2);
    CHECK(engine.start_attended_transfer(cid2, "8003", &err));
    t0 = engine.now_ms();
    engine.tick(t0 + 100);
    engine.tick(t0 + 220);
    CHECK(engine.cancel_attended_transfer(cid2));
    CHECK(engine.call(cid2)->state == CallState::Connected);
    // 咨询未接通时不能完成转接
    CHECK(engine.start_attended_transfer(cid2, "8003", &err));
    CHECK(!engine.complete_attended_transfer(cid2));
    engine.cancel_attended_transfer(cid2);
}
