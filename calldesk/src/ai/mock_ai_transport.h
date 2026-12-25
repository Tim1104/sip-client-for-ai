// SPDX-License-Identifier: GPL-3.0-or-later
// Mock AI 传输层：不建立真实 WebSocket，记录客户端发送帧并允许测试注入服务端 RTVI/音频/关闭事件
#pragma once

#include <map>
#include <string>
#include <vector>

#include "ai/ai_protocol.h"
#include "ai/ai_session.h"

namespace calldesk::ai {

class MockAiTransport : public IAiTransport {
public:
    bool auto_open = true;
    Listener* listener = nullptr;
    int connect_count = 0;
    std::string last_url;
    std::map<std::string, std::string> last_headers;
    std::vector<std::map<std::string, std::string>> headers_log;
    std::vector<std::vector<uint8_t>> sent;
    bool client_closed = false;
    int client_close_code = 0;
    int server_close_code = 0;
    std::string server_close_reason;

    void set_listener(Listener* l) override { listener = l; }

    void connect(const std::string& url, const std::map<std::string, std::string>& headers) override {
        ++connect_count;
        last_url = url;
        last_headers = headers;
        headers_log.push_back(headers);
        if (auto_open && listener) listener->on_transport_open();
    }

    void send_binary(const std::vector<uint8_t>& data) override { sent.push_back(data); }

    void close(int code) override {
        client_closed = true;
        client_close_code = code;
    }

    // ---- 测试注入 ----
    void server_send_binary(const std::vector<uint8_t>& data) {
        if (listener) listener->on_transport_binary(data);
    }
    void server_send_rtvi(const Json& rtvi) {
        server_send_binary(encode_frame(make_message_frame(rtvi)));
    }
    void server_send_audio(const std::vector<uint8_t>& pcm, uint32_t sample_rate = 8000) {
        server_send_binary(encode_frame(make_audio_frame(pcm, sample_rate, 1)));
    }
    void server_send_type(const std::string& type, const Json& data = Json()) {
        server_send_rtvi(make_rtvi(type, "", data));
    }
    void server_close(int code, const std::string& reason) {
        server_close_code = code;
        server_close_reason = reason;
        if (listener) listener->on_transport_closed(code, reason);
    }

    // ---- 断言辅助 ----
    std::vector<Json> sent_rtvi() const {
        std::vector<Json> out;
        for (const auto& bytes : sent) {
            PipecatFrame f;
            if (!decode_frame(bytes.data(), bytes.size(), f)) continue;
            if (f.kind != PipecatFrame::Kind::Message) continue;
            Json j;
            if (Json::parse(f.message_data, j)) out.push_back(j);
        }
        return out;
    }
    std::vector<PipecatFrame::Kind> sent_kinds() const {
        std::vector<PipecatFrame::Kind> out;
        for (const auto& bytes : sent) {
            PipecatFrame f;
            if (decode_frame(bytes.data(), bytes.size(), f)) out.push_back(f.kind);
        }
        return out;
    }
    int count_sent_type(const std::string& rtvi_type) const {
        int n = 0;
        for (const auto& j : sent_rtvi()) {
            if (j.at("type").str() == rtvi_type) ++n;
        }
        return n;
    }
    Json last_sent_rtvi() const {
        auto all = sent_rtvi();
        return all.empty() ? Json() : all.back();
    }
};

}  // namespace calldesk::ai
