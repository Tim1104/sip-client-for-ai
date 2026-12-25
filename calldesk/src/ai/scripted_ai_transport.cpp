// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/scripted_ai_transport.h"

namespace calldesk::ai {

ScriptedAiTransport::ScriptedAiTransport(std::shared_ptr<DeferredQueue> queue, std::string welcome)
    : queue_(std::move(queue)), welcome_(std::move(welcome)) {}

ScriptedAiTransport::~ScriptedAiTransport() {
    if (queue_) queue_->erase(this);
}

void ScriptedAiTransport::connect(const std::string& /*url*/,
                                  const std::map<std::string, std::string>& /*headers*/) {
    ++connect_count_;
    closed_ = false;
    server_closed_ = false;
    if (!queue_) return;
    queue_->post(this, [this]() {
        if (!closed_ && listener_) listener_->on_transport_open();
    });
}

void ScriptedAiTransport::reply(const Json& rtvi) {
    const std::vector<uint8_t> bytes = encode_frame(make_message_frame(rtvi));
    if (!queue_) return;
    queue_->post(this, [this, bytes]() {
        if (!closed_ && listener_) listener_->on_transport_binary(bytes);
    });
}

void ScriptedAiTransport::send_binary(const std::vector<uint8_t>& data) {
    PipecatFrame f;
    if (!decode_frame(data.data(), data.size(), f)) return;
    if (f.kind != PipecatFrame::Kind::Message) return;
    RtviMessage msg;
    if (!parse_rtvi_json(f.message_data, msg)) return;
    if (msg.type == "client-ready") {
        Json data_obj = Json::object();
        reply(make_rtvi("bot-ready", "", data_obj));
    } else if (msg.type == "send-text") {
        const std::string text = msg.data.is_object() && msg.data.find("text") &&
                                         msg.data.at("text").is_string()
                                     ? msg.data.at("text").str()
                                     : welcome_;
        // 演示脚本：对 send-text "Hello!" 回复欢迎语（与真实 AI 首句时序一致）
        const std::string content = (text == "Hello!" || text.empty()) ? welcome_ : text;
        Json d = Json::object();
        d["text"] = Json(content);
        reply(make_rtvi("bot-llm-started", msg.id, Json::object()));
        reply(make_rtvi("bot-llm-text", msg.id, d));
        reply(make_rtvi("bot-transcription", msg.id, d));
        reply(make_rtvi("bot-started-speaking", msg.id, Json::object()));
        reply(make_rtvi("bot-stopped-speaking", msg.id, Json::object()));
    }
    // client-tools.replace / llm-function-call-result：无需回应
}

void ScriptedAiTransport::close(int /*code*/) {
    closed_ = true;
    if (queue_) queue_->erase(this);
}

void ScriptedAiTransport::simulate_server_close(int code, const std::string& reason) {
    if (closed_) return;
    server_closed_ = true;
    closed_ = true;
    Listener* l = listener_;
    if (l) l->on_transport_closed(code, reason);
}

}  // namespace calldesk::ai
