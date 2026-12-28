// SPDX-License-Identifier: GPL-3.0-or-later
// AI 对接协议编解码（PRD 7.3）：Pipecat Protobuf Frame（frames.proto）+ RTVI JSON 封装
// + Client Tools 定义/解析 + 端点 URL 与握手请求头。零外部依赖（自研 protobuf wire 编解码）。
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/json.h"

namespace calldesk::ai {

// ---- Pipecat Protobuf 帧（package pipecat；oneof frame: text=1 audio=2 transcription=3
//      message=4 interruption=5）----
struct PipecatFrame {
    enum class Kind { Unknown, Text, Audio, Transcription, Message, Interruption };
    Kind kind = Kind::Unknown;
    uint64_t id = 0;
    std::string name;
    std::string text;          // TextFrame.text / TranscriptionFrame.text
    std::string user_id;       // TranscriptionFrame.user_id
    std::string timestamp;     // TranscriptionFrame.timestamp
    std::vector<uint8_t> audio;  // AudioRawFrame.audio（PCM16LE）
    uint32_t sample_rate = 0;
    uint32_t num_channels = 0;
    uint64_t pts = 0;
    bool has_pts = false;
    std::string message_data;  // MessageFrame.data（RTVI JSON 字符串）
};

std::vector<uint8_t> encode_frame(const PipecatFrame& frame);
bool decode_frame(const uint8_t* data, size_t size, PipecatFrame& out);

PipecatFrame make_message_frame(const Json& rtvi);
PipecatFrame make_audio_frame(const std::vector<uint8_t>& pcm, uint32_t sample_rate,
                              uint32_t channels = 1);
PipecatFrame make_text_frame(const std::string& text);
PipecatFrame make_transcription_frame(const std::string& text, const std::string& user_id,
                                      const std::string& timestamp);
// 打断（客户端「打断播报」与 CancelFrame 语义）：InterruptionFrame（field 5）
PipecatFrame make_interruption_frame();

// ---- RTVI 顶层封装（label 必须为 "rtvi-ai"）----
struct RtviMessage {
    std::string type;
    std::string id;
    Json data;
};

Json make_rtvi(const std::string& type, const std::string& id, const Json& data);
bool parse_rtvi(const Json& json, RtviMessage& out);
bool parse_rtvi_json(const std::string& text, RtviMessage& out);

Json rtvi_client_ready();  // type=client-ready
Json rtvi_send_text(const std::string& id, const std::string& content,
                    bool run_immediately = true, bool audio_response = true);
Json rtvi_client_tools_replace(const std::string& id);
Json rtvi_tool_result(const std::string& id, const std::string& function_name,
                      const std::string& tool_call_id, const Json& result);

// ---- Client Tools（PRD 7.3.8）----
extern const char* const kToolTransferToHuman;
extern const char* const kToolTransferToContact;
extern const char* const kToolTransferToExtension;
extern const char* const kToolHangUpCall;

// 本会话注册的 4 个工具定义（不注册 transfer_to_wakeup_service）
Json client_tool_definitions();

struct ToolCall {
    std::string function_name;      // 剥离 ctool_ 前缀后的本地工具名
    std::string raw_function_name;  // 服务端下发的原始名称
    std::string tool_call_id;
    Json args;
};
bool parse_tool_call(const RtviMessage& msg, ToolCall& out);
std::string strip_ctool_prefix(const std::string& name);

// ---- 端点 URL 与请求头（PRD 7.3.1 / 7.3.2 / 7.3.12）----
bool build_ai_url(const std::string& base, const std::string& agent_id,
                  int sample_rate_to_server, int sample_rate_from_server,
                  const std::string& room_number, std::string& out_url, std::string* error);

std::map<std::string, std::string> ai_headers(const std::string& api_key,
                                              const std::string& call_id,
                                              const std::string& caller_number);

// 7.3.12：room_number = 来电号码本身（提交给 AI / MCP），无 3–6 位限制；
// 仅匿名/无法解析为合法号码（Unknown）时返回空串。
std::string room_number_for_caller(const std::string& caller_number);

}  // namespace calldesk::ai
