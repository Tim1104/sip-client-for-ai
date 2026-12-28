// SPDX-License-Identifier: GPL-3.0-or-later
// M4 测试：AI 协议编解码（Protobuf/RTVI/Client Tools/URL/Headers）与会话状态机
// （建连时序、工具调用、告别语时序、打断、无响应 6s 转人工、重连 ≤3 次）
#include <memory>
#include <string>
#include <vector>

#include "ai/ai_protocol.h"
#include "ai/ai_session.h"
#include "ai/mock_ai_transport.h"
#include "core/time_util.h"

#include "test_harness.h"

using namespace calldesk;
using namespace calldesk::ai;

namespace {

const char* kUuid = "4dd560c2-dacb-4f62-9009-545ea2e63984";

struct AiListener : AiSessionListener {
    struct Tr {
        std::string speaker;
        std::string text;
        bool final = false;
    };
    std::vector<AiSessionState> states;
    int ready = 0;
    std::vector<std::vector<uint8_t>> audios;
    std::vector<int> audio_rates;
    std::vector<Tr> transcripts;
    std::vector<std::string> bot_texts;
    std::vector<ToolCall> tool_calls;
    std::vector<std::pair<FarewellAction, std::string>> farewells;
    int timeouts = 0;
    std::vector<std::string> failed;
    int barges = 0;
    std::vector<std::string> logs;

    void on_ai_state_changed(AiSessionState s) override { states.push_back(s); }
    void on_ai_ready() override { ++ready; }
    void on_ai_audio(const std::vector<uint8_t>& pcm, int sample_rate, int) override {
        audios.push_back(pcm);
        audio_rates.push_back(sample_rate);
    }
    void on_ai_transcript(const std::string& speaker, const std::string& text,
                          bool is_final) override {
        transcripts.push_back({speaker, text, is_final});
    }
    void on_ai_bot_text(const std::string& text) override { bot_texts.push_back(text); }
    void on_ai_tool_call(const ToolCall& call) override { tool_calls.push_back(call); }
    void on_ai_farewell_complete(FarewellAction action, const std::string& target) override {
        farewells.emplace_back(action, target);
    }
    void on_ai_timeout_to_human() override { ++timeouts; }
    void on_ai_failed(const std::string& reason) override { failed.push_back(reason); }
    void on_ai_barge_in() override { ++barges; }
    void on_ai_log(const std::string& message) override { logs.push_back(message); }
};

struct AiFixture {
    FakeClock clock;
    MockAiTransport transport;
    AiSessionConfig cfg;
    std::unique_ptr<AiSession> session;
    AiListener listener;

    explicit AiFixture(bool auto_open = true) {
        transport.auto_open = auto_open;
        cfg.endpoint = "wss://ai.example.com/api/v1/pipecat/realtime";
        cfg.agent_id = kUuid;
        cfg.api_key = "sk-test-key";
        cfg.call_id = "c-12345678";
        cfg.caller_number = "8002";
        session = std::make_unique<AiSession>(transport, clock, cfg);
        session->set_listener(&listener);
    }

    void advance(int ms) {
        clock.advance(ms);
        session->tick(clock.now_ms());
    }

    int64_t now() const { return clock.now_ms(); }

    bool open() {
        std::string err;
        return session->open(&err);
    }

    // 完成握手：bot-ready → 工具注册 → 500ms → send-text → Active
    void ready() {
        std::string err;
        session->open(&err);
        advance(100);
        transport.server_send_rtvi(make_rtvi("bot-ready", "", Json::object()));
        advance(500);
    }
};

std::vector<uint8_t> bytes(std::initializer_list<int> list) {
    std::vector<uint8_t> out;
    for (int v : list) out.push_back(static_cast<uint8_t>(v));
    return out;
}

}  // namespace

TEST(ai_protobuf_frame_codec) {
    // MessageFrame（RTVI JSON）
    Json rtvi = make_rtvi("client-ready", "", Json::object());
    const auto msg_bytes = encode_frame(make_message_frame(rtvi));
    CHECK(!msg_bytes.empty());
    PipecatFrame f;
    CHECK(decode_frame(msg_bytes.data(), msg_bytes.size(), f));
    CHECK(f.kind == PipecatFrame::Kind::Message);
    RtviMessage parsed;
    CHECK(parse_rtvi_json(f.message_data, parsed));
    CHECK_EQ(parsed.type, std::string("client-ready"));

    // AudioRawFrame（含采样率/声道）
    const auto pcm = bytes({0x01, 0x02, 0x03, 0x04, 0xFD, 0x7F});
    const auto audio_bytes = encode_frame(make_audio_frame(pcm, 16000, 1));
    CHECK(decode_frame(audio_bytes.data(), audio_bytes.size(), f));
    CHECK(f.kind == PipecatFrame::Kind::Audio);
    CHECK_EQ(f.sample_rate, static_cast<uint32_t>(16000));
    CHECK_EQ(f.num_channels, static_cast<uint32_t>(1));
    CHECK(f.audio == pcm);

    // TextFrame
    const auto text_bytes = encode_frame(make_text_frame("你好"));
    CHECK(decode_frame(text_bytes.data(), text_bytes.size(), f));
    CHECK(f.kind == PipecatFrame::Kind::Text);
    CHECK_EQ(f.text, std::string("你好"));

    // TranscriptionFrame
    const auto tr_bytes = encode_frame(make_transcription_frame("hello", "u1", "2026-01-01T00:00:00Z"));
    CHECK(decode_frame(tr_bytes.data(), tr_bytes.size(), f));
    CHECK(f.kind == PipecatFrame::Kind::Transcription);
    CHECK_EQ(f.text, std::string("hello"));
    CHECK_EQ(f.user_id, std::string("u1"));
    CHECK_EQ(f.timestamp, std::string("2026-01-01T00:00:00Z"));

    // InterruptionFrame
    const auto intr_bytes = encode_frame(make_interruption_frame());
    CHECK(decode_frame(intr_bytes.data(), intr_bytes.size(), f));
    CHECK(f.kind == PipecatFrame::Kind::Interruption);

    // 非法输入
    CHECK(!decode_frame(nullptr, 0, f));
    const uint8_t bad[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(!decode_frame(bad, sizeof(bad), f));
    const uint8_t wrong_field[] = {0x2A, 0x00};  // field 5 wire 2 合法（Interruption）
    CHECK(decode_frame(wrong_field, sizeof(wrong_field), f));
    const uint8_t unknown_field[] = {0x7A, 0x01, 0x41};  // field 15：未知，忽略
    CHECK(!decode_frame(unknown_field, sizeof(unknown_field), f));
    // 长度越界
    const uint8_t truncated[] = {0x22, 0x10, 0x0A, 0x02};
    CHECK(!decode_frame(truncated, sizeof(truncated), f));
}

TEST(ai_rtvi_and_client_tools) {
    // RTVI 顶层校验
    RtviMessage msg;
    CHECK(parse_rtvi(make_rtvi("bot-ready", "", Json::object()), msg));
    CHECK_EQ(msg.type, std::string("bot-ready"));
    Json bad = Json::object();
    bad["label"] = "other";
    bad["type"] = "bot-ready";
    CHECK(!parse_rtvi(bad, msg));

    // client-ready
    Json cr = rtvi_client_ready();
    CHECK_EQ(cr.at("label").str(), std::string("rtvi-ai"));
    CHECK_EQ(cr.at("type").str(), std::string("client-ready"));
    // 真实 Pipecat RTVI 服务端要求每条消息带唯一 id（client-ready 也必须带）
    CHECK(!cr.at("id").str().empty());
    CHECK_EQ(cr.at("data").at("version").str(), std::string("1.1.0"));
    CHECK(!cr.at("data").at("about").at("library").str().empty());

    // send-text
    Json st = rtvi_send_text("id-1", "Hello!");
    CHECK_EQ(st.at("type").str(), std::string("send-text"));
    CHECK_EQ(st.at("id").str(), std::string("id-1"));
    CHECK_EQ(st.at("data").at("content").str(), std::string("Hello!"));
    CHECK(st.at("data").at("options").at("run_immediately").as_bool());
    CHECK(st.at("data").at("options").at("audio_response").as_bool());

    // Client Tools：4 个，不注册 transfer_to_wakeup_service
    Json defs = client_tool_definitions();
    CHECK_EQ(defs.size(), static_cast<size_t>(4));
    bool has_human = false, has_contact = false, has_ext = false, has_hangup = false;
    bool has_wakeup = false;
    for (const auto& d : defs.items()) {
        CHECK_EQ(d.at("type").str(), std::string("function"));
        const std::string name = d.at("name").str();
        CHECK_EQ(d.at("parameters").at("type").str(), std::string("object"));
        CHECK(d.at("parameters").at("properties").is_object());
        CHECK(d.at("parameters").at("required").is_array());
        CHECK_EQ(d.at("parameters").at("additionalProperties").as_bool(true), false);
        if (name == "transfer_to_human") has_human = true;
        if (name == "transfer_to_contact") {
            has_contact = true;
            CHECK(d.at("parameters").at("properties").contains("contact"));
            CHECK(d.at("parameters").at("properties").contains("reason"));
            bool req_contact = false;
            for (const auto& r : d.at("parameters").at("required").items()) {
                if (r.str() == "contact") req_contact = true;
            }
            CHECK(req_contact);
        }
        if (name == "transfer_to_extension") {
            has_ext = true;
            CHECK(d.at("parameters").at("properties").contains("extension"));
        }
        if (name == "hang_up_call") has_hangup = true;
        if (name == "transfer_to_wakeup_service") has_wakeup = true;
    }
    CHECK(has_human);
    CHECK(has_contact);
    CHECK(has_ext);
    CHECK(has_hangup);
    CHECK(!has_wakeup);

    // client-tools.replace 包装
    Json replace = rtvi_client_tools_replace("msg_1");
    CHECK_EQ(replace.at("type").str(), std::string("client-message"));
    CHECK_EQ(replace.at("data").at("t").str(), std::string("client-tools.replace"));
    CHECK_EQ(replace.at("data").at("d").at("tools").size(), static_cast<size_t>(4));

    // llm-function-call 解析（剥离 ctool_ 前缀）
    CHECK_EQ(strip_ctool_prefix("ctool_transfer_to_extension"),
             std::string("transfer_to_extension"));
    CHECK_EQ(strip_ctool_prefix("hang_up_call"), std::string("hang_up_call"));
    RtviMessage call_msg;
    Json data = Json::object();
    data["function_name"] = "ctool_transfer_to_contact";
    data["tool_call_id"] = "call_1";
    Json args = Json::object();
    args["contact"] = "王蕾";
    args["reason"] = "客户要求";
    data["args"] = args;
    CHECK(parse_rtvi(make_rtvi("llm-function-call", "", data), call_msg));
    ToolCall call;
    CHECK(parse_tool_call(call_msg, call));
    CHECK_EQ(call.function_name, std::string("transfer_to_contact"));
    CHECK_EQ(call.raw_function_name, std::string("ctool_transfer_to_contact"));
    CHECK_EQ(call.tool_call_id, std::string("call_1"));
    CHECK_EQ(call.args.at("contact").str(), std::string("王蕾"));

    // 缺 tool_call_id → 解析失败
    Json bad_data = data;
    bad_data.erase("tool_call_id");
    RtviMessage bad_msg;
    CHECK(parse_rtvi(make_rtvi("llm-function-call", "", bad_data), bad_msg));
    CHECK(!parse_tool_call(bad_msg, call));

    // 工具结果封装
    Json result = Json::object();
    result["status"] = "accepted";
    Json tr = rtvi_tool_result("msg_tool_result_1", "ctool_transfer_to_contact", "call_1", result);
    CHECK_EQ(tr.at("type").str(), std::string("llm-function-call-result"));
    CHECK_EQ(tr.at("data").at("function_name").str(), std::string("ctool_transfer_to_contact"));
    CHECK_EQ(tr.at("data").at("result").at("status").str(), std::string("accepted"));
}

TEST(ai_url_and_headers) {
    std::string url;
    std::string err;
    CHECK(build_ai_url("wss://ai.example.com/api/v1/pipecat/realtime", kUuid, 16000, 8000, "8002",
                       url, &err));
    CHECK(url.find("wss://ai.example.com/api/v1/pipecat/realtime?") == 0);
    CHECK(url.find("agent_id=4dd560c2-dacb-4f62-9009-545ea2e63984") != std::string::npos);
    CHECK(url.find("enable_rtvi=true") != std::string::npos);
    CHECK(url.find("sample_rate_to_server=16000") != std::string::npos);
    CHECK(url.find("sample_rate_from_server=8000") != std::string::npos);
    CHECK(url.find("room_number=8002") != std::string::npos);

    // 空 room_number 不传
    CHECK(build_ai_url("wss://ai.example.com/ws", kUuid, 16000, 8000, "", url, &err));
    CHECK(url.find("room_number") == std::string::npos);

    // 既有 query 保留，同名键被覆盖
    CHECK(build_ai_url("wss://ai.example.com/ws?foo=1&enable_rtvi=false", kUuid, 24000, 16000,
                       "", url, &err));
    CHECK(url.find("foo=1") != std::string::npos);
    CHECK(url.find("enable_rtvi=true") != std::string::npos);
    CHECK(url.find("enable_rtvi=false") == std::string::npos);
    CHECK(url.find("sample_rate_to_server=24000") != std::string::npos);

    // 非法 Agent ID / 端点
    CHECK(!build_ai_url("wss://ai.example.com/ws", "not-a-uuid", 16000, 8000, "", url, &err));
    CHECK(err.find("Agent ID") != std::string::npos);
    CHECK(!build_ai_url("http://ai.example.com/ws", kUuid, 16000, 8000, "", url, &err));
    CHECK(!build_ai_url("ws://ai.example.com/ws", kUuid, 16000, 8000, "", url, &err));
    // localhost 允许 ws://
    CHECK(build_ai_url("ws://localhost:8080/ai", kUuid, 16000, 8000, "", url, &err));

    // 请求头：无 API Key 时不带 Authorization 与 X-SIP-*
    auto h0 = ai_headers("", "c-1", "8002");
    CHECK(h0.empty());
    auto h = ai_headers("sk-abc", "c-1", "8002");
    CHECK_EQ(h["Authorization"], std::string("Bearer sk-abc"));
    CHECK_EQ(h["X-SIP-Call-UUID"], std::string("c-1"));
    CHECK_EQ(h["X-SIP-Caller"], std::string("8002"));
    // 外线带 + 号：不传 X-SIP-Caller
    auto h2 = ai_headers("sk-abc", "c-2", "+8613800138000");
    CHECK_EQ(h2.count("X-SIP-Caller"), static_cast<size_t>(0));
    CHECK_EQ(h2["X-SIP-Call-UUID"], std::string("c-2"));
    // 匿名/英文主叫不传 X-SIP-Caller
    auto h3 = ai_headers("sk-abc", "c-3", "anonymous");
    CHECK_EQ(h3.count("X-SIP-Caller"), static_cast<size_t>(0));

    // room_number 推导（7.3.12）：room_number = 来电号码本身，无 3–6 位限制
    CHECK_EQ(room_number_for_caller("8002"), std::string("8002"));
    CHECK_EQ(room_number_for_caller("123"), std::string("123"));
    CHECK_EQ(room_number_for_caller("13800138000"), std::string("13800138000"));
    CHECK_EQ(room_number_for_caller("+8613800138000"), std::string("+8613800138000"));
    CHECK_EQ(room_number_for_caller("anonymous"), std::string(""));
}

TEST(ai_handshake_sequence_normal) {
    AiFixture f;
    CHECK(f.open());
    CHECK(f.session->state() == AiSessionState::Handshaking);
    CHECK_EQ(f.transport.connect_count, 1);
    CHECK(f.transport.last_url.find("room_number=8002") != std::string::npos);
    CHECK_EQ(f.transport.last_headers["Authorization"], std::string("Bearer sk-test-key"));
    CHECK_EQ(f.transport.last_headers["X-SIP-Call-UUID"], std::string("c-12345678"));
    CHECK_EQ(f.transport.last_headers["X-SIP-Caller"], std::string("8002"));
    // 第 2 步：只发送 client-ready
    CHECK_EQ(f.transport.sent.size(), static_cast<size_t>(1));
    auto sent = f.transport.sent_rtvi();
    CHECK_EQ(static_cast<int>(sent.size()), 1);
    if (!sent.empty()) {
        CHECK_EQ(sent[0].at("type").str(), std::string("client-ready"));
        CHECK_EQ(sent[0].at("data").at("version").str(), std::string("1.1.0"));
    }
    // 等待 bot-ready（<10s）
    f.advance(3000);
    CHECK(f.session->state() == AiSessionState::Handshaking);
    CHECK_EQ(f.transport.sent.size(), static_cast<size_t>(1));
    // bot-ready → 立即整表注册工具
    Json br = Json::object();
    br["version"] = "1.1.0";
    f.transport.server_send_rtvi(make_rtvi("bot-ready", "", br));
    sent = f.transport.sent_rtvi();
    CHECK_EQ(static_cast<int>(sent.size()), 2);
    if (sent.size() >= 2) {
        CHECK_EQ(sent[1].at("type").str(), std::string("client-message"));
        CHECK_EQ(sent[1].at("data").at("t").str(), std::string("client-tools.replace"));
        CHECK_EQ(sent[1].at("data").at("d").at("tools").size(), static_cast<size_t>(4));
    }
    // 重复 bot-ready 不重复注册
    f.transport.server_send_rtvi(make_rtvi("bot-ready", "", br));
    CHECK_EQ(static_cast<int>(f.transport.sent_rtvi().size()), 2);
    // 等待 0.5 s 后发送首句 "Hello!"
    f.advance(499);
    CHECK_EQ(static_cast<int>(f.transport.sent_rtvi().size()), 2);
    CHECK(f.session->state() == AiSessionState::Handshaking);
    f.advance(1);
    const int64_t active_at = f.now();
    CHECK(f.session->state() == AiSessionState::Active);
    CHECK_EQ(f.listener.ready, 1);
    sent = f.transport.sent_rtvi();
    CHECK_EQ(static_cast<int>(sent.size()), 3);
    if (sent.size() >= 3) {
        CHECK_EQ(sent[2].at("type").str(), std::string("send-text"));
        CHECK_EQ(sent[2].at("data").at("content").str(), std::string("Hello!"));
        CHECK(sent[2].at("data").at("options").at("run_immediately").as_bool());
        CHECK(sent[2].at("data").at("options").at("audio_response").as_bool());
    }
    CHECK(f.session->uplink_allowed());
    CHECK_EQ(f.session->backend_connect_ms(), 0);

    // 上行音频：按 sample_rate_to_server 封帧
    const auto pcm = bytes({1, 2, 3, 4});
    CHECK(f.session->send_uplink_audio(pcm));
    auto kinds = f.transport.sent_kinds();
    CHECK(kinds.back() == PipecatFrame::Kind::Audio);
    PipecatFrame frame;
    CHECK(decode_frame(f.transport.sent.back().data(), f.transport.sent.back().size(), frame));
    CHECK_EQ(frame.sample_rate, static_cast<uint32_t>(16000));
    CHECK_EQ(frame.num_channels, static_cast<uint32_t>(1));
    CHECK(frame.audio == pcm);
    // 空音频不发送
    const size_t sent_before = f.transport.sent.size();
    CHECK(!f.session->send_uplink_audio({}));
    CHECK_EQ(f.transport.sent.size(), sent_before);

    // 下行音频首帧延迟与转发
    f.advance(250);
    f.transport.server_send_audio(bytes({9, 8, 7}), 8000);
    CHECK_EQ(f.listener.audios.size(), static_cast<size_t>(1));
    if (!f.listener.audios.empty()) {
        CHECK(f.listener.audios[0] == bytes({9, 8, 7}));
        CHECK_EQ(f.listener.audio_rates[0], 8000);
    }
    CHECK_EQ(f.session->first_audio_ms(), static_cast<int>(f.now() - active_at));
}

TEST(ai_bot_ready_timeout_continues) {
    AiFixture f;
    CHECK(f.open());
    f.advance(9999);
    CHECK_EQ(static_cast<int>(f.transport.sent_rtvi().size()), 1);
    CHECK(f.session->state() == AiSessionState::Handshaking);
    // 10 s 无 bot-ready：告警并继续注册工具（不视为失败）
    f.advance(1);
    auto sent = f.transport.sent_rtvi();
    CHECK_EQ(static_cast<int>(sent.size()), 2);
    if (sent.size() >= 2) {
        CHECK_EQ(sent[1].at("data").at("t").str(), std::string("client-tools.replace"));
    }
    CHECK(f.session->state() == AiSessionState::Handshaking);
    // 再 0.5 s 发首句进入 Active
    f.advance(500);
    CHECK(f.session->state() == AiSessionState::Active);
    CHECK_EQ(f.listener.ready, 1);
    CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(0));
    // 迟到的 bot-ready 被忽略
    f.transport.server_send_rtvi(make_rtvi("bot-ready", "", Json::object()));
    CHECK_EQ(static_cast<int>(f.transport.sent_rtvi().size()), 3);
}

TEST(ai_transcripts_bot_events_and_no_response_timeout) {
    AiFixture f;
    f.ready();
    // 客户转写（中间/最终）
    Json d = Json::object();
    d["text"] = "你好";
    d["user_id"] = "u";
    d["timestamp"] = "t";
    d["final"] = false;
    f.transport.server_send_rtvi(make_rtvi("user-transcription", "", d));
    CHECK_EQ(f.listener.transcripts.size(), static_cast<size_t>(1));
    if (!f.listener.transcripts.empty()) {
        CHECK_EQ(f.listener.transcripts[0].speaker, std::string("customer"));
        CHECK_EQ(f.listener.transcripts[0].text, std::string("你好"));
        CHECK(!f.listener.transcripts[0].final);
    }
    // 中间结果不启动超时计时
    f.advance(10000);
    CHECK_EQ(f.listener.timeouts, 0);
    // 最终结果 → 6 s 内 AI 无响应则本地超时转人工
    d["final"] = true;
    f.transport.server_send_rtvi(make_rtvi("user-transcription", "", d));
    CHECK(f.listener.transcripts.back().final);
    f.advance(5999);
    CHECK_EQ(f.listener.timeouts, 0);
    f.advance(1);
    CHECK_EQ(f.listener.timeouts, 1);
    f.advance(10000);
    CHECK_EQ(f.listener.timeouts, 1);  // 每轮只触发一次

    // 下一轮：AI 开始响应即清除超时
    f.transport.server_send_type("user-stopped-speaking");
    f.advance(3000);
    f.transport.server_send_type("bot-llm-started");
    f.advance(10000);
    CHECK_EQ(f.listener.timeouts, 1);
    Json txt = Json::object();
    txt["text"] = "正在为";
    f.transport.server_send_rtvi(make_rtvi("bot-llm-text", "", txt));
    CHECK_EQ(f.listener.bot_texts.size(), static_cast<size_t>(1));
    Json out = Json::object();
    out["text"] = "您好，这里是客服中心";
    f.transport.server_send_rtvi(make_rtvi("bot-output", "", out));
    CHECK_EQ(f.listener.transcripts.back().speaker, std::string("ai"));
    CHECK_EQ(f.listener.transcripts.back().text, std::string("您好，这里是客服中心"));
    CHECK(f.listener.transcripts.back().final);
    Json bt = Json::object();
    bt["text"] = "请问有什么可以帮您？";
    f.transport.server_send_rtvi(make_rtvi("bot-transcription", "", bt));
    CHECK_EQ(f.listener.transcripts.back().text, std::string("请问有什么可以帮您？"));
    f.transport.server_send_type("bot-started-speaking");
    CHECK(f.session->bot_speaking());
    f.transport.server_send_type("bot-stopped-speaking");
    CHECK(!f.session->bot_speaking());

    // 客户开始说话：barge-in 并取消超时计时
    f.transport.server_send_type("user-stopped-speaking");
    f.advance(4000);
    f.transport.server_send_type("user-started-speaking");
    CHECK_EQ(f.listener.barges, 1);
    f.advance(5000);
    CHECK_EQ(f.listener.timeouts, 1);
    // 再一轮最终转写 + 下行音频清除超时
    d["final"] = true;
    f.transport.server_send_rtvi(make_rtvi("user-transcription", "", d));
    f.advance(5000);
    f.transport.server_send_audio(bytes({1, 2}), 8000);
    f.advance(2000);
    CHECK_EQ(f.listener.timeouts, 1);
}

TEST(ai_cancel_response_and_barge_in) {
    AiFixture f;
    f.ready();
    const size_t before = f.transport.sent.size();
    f.session->cancel_response();
    CHECK_EQ(f.transport.sent.size(), before + 1);
    auto kinds = f.transport.sent_kinds();
    CHECK(kinds.back() == PipecatFrame::Kind::Interruption);
    CHECK_EQ(f.listener.barges, 1);
    CHECK(f.session->uplink_allowed());
    CHECK(!f.session->bot_speaking());
    // 非 Active 时不发送
    f.session->close(1000);
    const size_t after_close = f.transport.sent.size();
    f.session->cancel_response();
    CHECK_EQ(f.transport.sent.size(), after_close);
}

TEST(ai_tool_call_farewell_without_audio) {
    AiFixture f;
    f.ready();
    Json data = Json::object();
    data["function_name"] = "ctool_transfer_to_contact";
    data["tool_call_id"] = "call_1";
    Json args = Json::object();
    args["contact"] = "王蕾";
    data["args"] = args;
    f.transport.server_send_rtvi(make_rtvi("llm-function-call", "", data));
    CHECK_EQ(f.listener.tool_calls.size(), static_cast<size_t>(1));
    if (f.listener.tool_calls.empty()) return;
    const ToolCall call = f.listener.tool_calls[0];
    CHECK_EQ(call.function_name, std::string("transfer_to_contact"));

    Json result = Json::object();
    result["status"] = "accepted";
    result["transfer_state"] = "waiting_for_audio";
    f.session->complete_tool_call(call, result);
    auto sent = f.transport.sent_rtvi();
    CHECK(!sent.empty());
    const Json& res = sent.back();
    CHECK_EQ(res.at("type").str(), std::string("llm-function-call-result"));
    CHECK_EQ(res.at("data").at("function_name").str(), std::string("ctool_transfer_to_contact"));
    CHECK_EQ(res.at("data").at("tool_call_id").str(), std::string("call_1"));
    CHECK_EQ(res.at("data").at("result").at("status").str(), std::string("accepted"));
    CHECK(res.at("id").str().find("msg_tool_result_") == 0);

    // 告别语时序：2.0 s 内无下行音频 → 直接执行动作；期间丢弃客户上行音频
    const int64_t t0 = f.now();
    f.session->begin_farewell(FarewellAction::Transfer, "8002");
    CHECK(f.session->farewell_pending());
    CHECK(!f.session->uplink_allowed());
    CHECK(!f.session->send_uplink_audio(bytes({1, 2})));
    f.advance(1999);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(0));
    f.advance(1);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(1));
    if (!f.listener.farewells.empty()) {
        CHECK(f.listener.farewells[0].first == FarewellAction::Transfer);
        CHECK_EQ(f.listener.farewells[0].second, std::string("8002"));
    }
    CHECK(f.session->farewell_fired());
    CHECK(f.now() - t0 == 2000);
    // 只触发一次
    f.advance(5000);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(1));
}

TEST(ai_farewell_with_audio_and_silence_window) {
    AiFixture f;
    f.ready();
    f.session->begin_farewell(FarewellAction::HangUp, "");
    // 告别音频正常转发（即使 farewell 状态）
    f.advance(500);
    f.transport.server_send_audio(bytes({0x11, 0x22}), 8000);
    CHECK_EQ(f.listener.audios.size(), static_cast<size_t>(1));
    f.advance(100);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(0));  // 有音频，不走 2s 无音频兜底
    // bot-stopped-speaking 后 600 ms 静默窗口
    f.transport.server_send_type("bot-stopped-speaking");
    f.advance(599);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(0));
    // 窗口内又有下行音频：重置 600 ms
    f.transport.server_send_audio(bytes({0x33}), 8000);
    f.advance(599);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(0));
    f.advance(1);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(1));
    if (!f.listener.farewells.empty()) {
        CHECK(f.listener.farewells[0].first == FarewellAction::HangUp);
    }

    // 有音频但服务端始终不发 bot-stopped-speaking：静默 2 s 兜底
    AiFixture g;
    g.ready();
    g.session->begin_farewell(FarewellAction::Transfer, "8005");
    g.advance(300);
    g.transport.server_send_audio(bytes({0x44}), 8000);
    g.advance(1900);
    CHECK_EQ(g.listener.farewells.size(), static_cast<size_t>(0));
    g.advance(100);
    CHECK_EQ(g.listener.farewells.size(), static_cast<size_t>(1));
}

TEST(ai_resume_after_failed_transfer) {
    AiFixture f;
    f.ready();
    f.session->begin_farewell(FarewellAction::Transfer, "8002");
    f.advance(800);
    CHECK(!f.session->uplink_allowed());
    // 转接失败：恢复 AI 接待与上行音频
    f.session->resume_after_failed_transfer();
    CHECK(f.session->uplink_allowed());
    CHECK(!f.session->farewell_pending());
    CHECK(f.session->send_uplink_audio(bytes({1, 2, 3})));
    f.advance(5000);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(0));
    // 恢复后可再次进入告别流程
    f.session->begin_farewell(FarewellAction::Transfer, "8005");
    f.advance(2000);
    CHECK_EQ(f.listener.farewells.size(), static_cast<size_t>(1));
    CHECK_EQ(f.listener.farewells[0].second, std::string("8005"));
}

TEST(ai_reconnect_backoff_and_exhaustion) {
    AiFixture f;
    f.ready();
    CHECK_EQ(f.listener.ready, 1);
    // 通话中 ws 非预期关闭（4002 = PipelineError）→ 重连
    f.transport.server_close(4002, "PipelineError");
    CHECK(f.session->state() == AiSessionState::Reconnecting);
    CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(0));
    CHECK(!f.session->uplink_allowed());
    // 1 s 退避后第 1 次重连
    f.advance(999);
    CHECK_EQ(f.transport.connect_count, 1);
    f.advance(1);
    CHECK_EQ(f.transport.connect_count, 2);
    CHECK(f.session->state() == AiSessionState::Handshaking);
    CHECK_EQ(f.session->reconnect_attempts(), 1);
    // 重新握手成功 → Active（再次发送 client-ready / replace / send-text）
    CHECK_EQ(f.transport.sent_rtvi().back().at("type").str(), std::string("client-ready"));
    f.advance(100);
    f.transport.server_send_rtvi(make_rtvi("bot-ready", "", Json::object()));
    f.advance(500);
    CHECK(f.session->state() == AiSessionState::Active);
    CHECK_EQ(f.listener.ready, 2);
    CHECK_EQ(f.session->reconnect_attempts(), 0);  // 恢复后计数清零

    // 再次断开并持续失败：1s → 2s → 4s，最多 3 次，然后 backend_disconnected
    f.transport.server_close(4006, "network");
    CHECK(f.session->state() == AiSessionState::Reconnecting);
    // 第 1 次尝试（+1s）在握手阶段即被关闭
    f.advance(1000);
    CHECK_EQ(f.transport.connect_count, 3);
    f.transport.server_close(1006, "reset");
    // 第 2 次（+2s）
    f.advance(1999);
    CHECK_EQ(f.transport.connect_count, 3);
    f.advance(1);
    CHECK_EQ(f.transport.connect_count, 4);
    CHECK_EQ(f.session->reconnect_attempts(), 2);
    f.transport.server_close(1006, "reset");
    // 第 3 次（+4s）
    f.advance(3999);
    CHECK_EQ(f.transport.connect_count, 4);
    f.advance(1);
    CHECK_EQ(f.transport.connect_count, 5);
    CHECK_EQ(f.session->reconnect_attempts(), 3);
    f.transport.server_close(1006, "reset");
    // 已用尽 3 次 → 失败结束
    CHECK(f.session->state() == AiSessionState::Closed);
    CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(1));
    if (!f.listener.failed.empty()) {
        CHECK_EQ(f.listener.failed.back(), std::string("backend_disconnected"));
    }
    f.advance(10000);
    CHECK_EQ(f.transport.connect_count, 5);  // 不再重连
}

TEST(ai_connect_failures_and_fatal_error) {
    // 1) 建连超时（30 s）
    {
        AiFixture f(false);
        CHECK(f.open());
        CHECK(f.session->state() == AiSessionState::Connecting);
        CHECK(!f.session->uplink_allowed());
        f.advance(29999);
        CHECK(f.session->state() == AiSessionState::Connecting);
        f.advance(1);
        CHECK(f.session->state() == AiSessionState::Closed);
        CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(1));
        if (!f.listener.failed.empty()) {
            CHECK_EQ(f.listener.failed.back(), std::string("connect_failed"));
        }
        // 建连失败不重连，也不发送任何消息
        CHECK(f.transport.sent.empty());
        f.advance(5000);
        CHECK_EQ(f.transport.connect_count, 1);
    }
    // 2) 握手阶段被服务端拒绝（401/403）→ connect_failed
    {
        AiFixture f(true);
        CHECK(f.open());
        f.advance(50);
        f.transport.server_close(401, "unauthorized");
        CHECK(f.session->state() == AiSessionState::Closed);
        CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(1));
        CHECK_EQ(f.listener.failed.back(), std::string("connect_failed"));
        CHECK_EQ(f.session->last_close_code(), 401);
        CHECK(!f.session->uplink_allowed());
    }
    // 3) 重连次数配置为 0：断开即失败
    {
        AiFixture f;
        f.cfg.ws_reconnect_max = 0;
        f.session = std::make_unique<AiSession>(f.transport, f.clock, f.cfg);
        f.session->set_listener(&f.listener);
        f.transport.set_listener(f.session.get());
        f.ready();
        f.transport.server_close(1006, "drop");
        CHECK(f.session->state() == AiSessionState::Closed);
        CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(1));
        CHECK_EQ(f.listener.failed.back(), std::string("backend_disconnected"));
    }
    // 4) RTVI fatal error → fatal_error 回调
    {
        AiFixture f;
        f.ready();
        Json err = Json::object();
        err["error"] = "Pipeline failed";
        err["fatal"] = true;
        f.transport.server_send_rtvi(make_rtvi("error", "", err));
        CHECK_EQ(f.listener.failed.size(), static_cast<size_t>(1));
        CHECK_EQ(f.listener.failed.back(), std::string("fatal_error"));
    }
}

TEST(ai_open_validation_and_local_close) {
    AiFixture f;
    f.cfg.agent_id = "bad-agent";
    f.session = std::make_unique<AiSession>(f.transport, f.clock, f.cfg);
    std::string err;
    CHECK(!f.session->open(&err));
    CHECK(!err.empty());
    CHECK_EQ(f.transport.connect_count, 0);

    AiFixture g;
    g.cfg.api_key.clear();
    g.session = std::make_unique<AiSession>(g.transport, g.clock, g.cfg);
    CHECK(!g.session->open(&err));
    CHECK(!err.empty());
    CHECK_EQ(g.transport.connect_count, 0);

    // 本地关闭：不重连、回调 Closed、不再发送上行
    AiFixture h;
    h.ready();
    h.session->close(1000);
    CHECK(h.session->state() == AiSessionState::Closed);
    CHECK(h.transport.client_closed);
    CHECK_EQ(h.transport.client_close_code, 1000);
    CHECK(!h.session->send_uplink_audio(bytes({1})));
    // 随后的传输层关闭事件被忽略
    const size_t failed_before = h.listener.failed.size();
    h.transport.server_close(1000, "normal");
    CHECK(h.session->state() == AiSessionState::Closed);
    CHECK_EQ(h.listener.failed.size(), failed_before);
    h.advance(10000);
    CHECK_EQ(h.transport.connect_count, 1);
    CHECK_EQ(static_cast<int>(h.transport.sent_rtvi().size()) >= 3 ? 1 : 0, 1);

    // 一次会话对象关闭后可用新配置重新 open（新通话复用）
    AiFixture r;
    r.ready();
    r.session->close(1000);
    CHECK(r.session->open(&err));
    CHECK(r.session->state() == AiSessionState::Handshaking);
    CHECK_EQ(r.transport.connect_count, 2);
}
