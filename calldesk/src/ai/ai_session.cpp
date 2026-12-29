// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/ai_session.h"

#include <algorithm>

#include "core/crypto.h"
#include "core/rules/config_rules.h"

namespace calldesk::ai {

AiSession::AiSession(IAiTransport& transport, Clock& clock, AiSessionConfig config)
    : transport_(transport), clock_(clock), cfg_(std::move(config)) {
    transport_.set_listener(this);
}

AiSession::~AiSession() { transport_.set_listener(nullptr); }

void AiSession::set_state(AiSessionState s) {
    if (state_ == s) return;
    state_ = s;
    if (listener_) listener_->on_ai_state_changed(state_);
}

void AiSession::log(const std::string& message) {
    if (listener_) listener_->on_ai_log(message);
}

bool AiSession::open(std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (state_ != AiSessionState::Idle && state_ != AiSessionState::Closed) {
        return fail("AI 会话已在进行中");
    }
    const rules::Validation v =
        rules::validate_ai_connection(cfg_.endpoint, cfg_.agent_id, cfg_.api_key);
    if (!v.ok) return fail(v.message);

    std::string url;
    std::string room = rules::trim(cfg_.room_number);
    if (room.empty()) room = room_number_for_caller(cfg_.caller_number);
    if (!build_ai_url(cfg_.endpoint, cfg_.agent_id, cfg_.sample_rate_to_server,
                      cfg_.sample_rate_from_server, room, url, error)) {
        return false;
    }
    url_ = url;
    headers_ = ai_headers(cfg_.api_key, cfg_.call_id, cfg_.caller_number);

    // 重置状态
    backend_connect_ms_ = -1;
    first_audio_ms_ = -1;
    ready_at_ms_ = 0;
    bot_ready_ = false;
    tools_sent_ = false;
    welcome_sent_ = false;
    bot_ready_deadline_ms_ = 0;
    welcome_at_ms_ = 0;
    reconnect_attempts_ = 0;
    reconnect_at_ms_ = 0;
    last_close_code_ = 0;
    last_close_reason_.clear();
    bot_speaking_ = false;
    bot_generating_ = false;
    bot_tts_ = false;
    last_bot_transcript_.clear();
    no_response_armed_ = false;
    no_response_deadline_ms_ = 0;
    farewell_ = false;
    farewell_fired_ = false;
    farewell_audio_seen_ = false;
    farewell_bot_stopped_ = false;
    farewell_start_ms_ = 0;
    last_farewell_audio_ms_ = 0;
    farewell_silence_deadline_ms_ = 0;
    farewell_target_.clear();
    tool_result_seq_ = 0;

    connect_start_ms_ = now_ms();
    in_flight_ = true;
    set_state(AiSessionState::Connecting);
    transport_.connect(url_, headers_);
    return true;
}

void AiSession::close(int code) {
    if (state_ == AiSessionState::Idle || state_ == AiSessionState::Closed) return;
    in_flight_ = false;
    farewell_ = false;
    bot_speaking_ = false;
    bot_generating_ = false;
    bot_tts_ = false;
    no_response_armed_ = false;
    transport_.close(code);
    set_state(AiSessionState::Closed);
}

void AiSession::send_rtvi(const Json& rtvi) {
    const std::vector<uint8_t> bytes = encode_frame(make_message_frame(rtvi));
    if (!bytes.empty()) transport_.send_binary(bytes);
}

void AiSession::fail_session(const std::string& reason) {
    if (state_ == AiSessionState::Closed) return;
    in_flight_ = false;
    farewell_ = false;
    no_response_armed_ = false;
    if (listener_) listener_->on_ai_failed(reason);
    set_state(AiSessionState::Closed);
}

void AiSession::handle_connect_failure() {
    in_flight_ = false;
    if (state_ == AiSessionState::Reconnecting) {
        if (reconnect_attempts_ < cfg_.ws_reconnect_max) {
            reconnect_at_ms_ = now_ms() + backoff_ms(reconnect_attempts_);
        } else {
            fail_session("backend_disconnected");
        }
        return;
    }
    fail_session("connect_failed");
}

void AiSession::start_reconnect_attempt() {
    ++reconnect_attempts_;
    in_flight_ = true;
    connect_start_ms_ = now_ms();
    transport_.connect(url_, headers_);
}

void AiSession::handle_unexpected_close() {
    if (cfg_.ws_reconnect_max <= 0) {
        fail_session("backend_disconnected");
        return;
    }
    reconnect_attempts_ = 0;
    in_flight_ = false;
    reconnect_at_ms_ = now_ms() + backoff_ms(0);
    set_state(AiSessionState::Reconnecting);
}

void AiSession::on_transport_open() {
    if (state_ == AiSessionState::Connecting || state_ == AiSessionState::Reconnecting) {
        in_flight_ = false;
        if (backend_connect_ms_ < 0) {
            backend_connect_ms_ = static_cast<int>(
                std::max<int64_t>(0, now_ms() - connect_start_ms_));
        }
        bot_ready_ = false;
        tools_sent_ = false;
        welcome_sent_ = false;
        bot_ready_deadline_ms_ = now_ms() + cfg_.bot_ready_timeout_ms;
        set_state(AiSessionState::Handshaking);
        // 第 2 步：发送 client-ready
        send_rtvi(rtvi_client_ready());
        return;
    }
    if (state_ == AiSessionState::Closed) {
        transport_.close(1000);
    }
}

void AiSession::send_tools_and_schedule_welcome() {
    if (tools_sent_) return;
    tools_sent_ = true;
    // 第 4 步：注册 Client Tools（整表替换）
    send_rtvi(rtvi_client_tools_replace(uuid_v4()));
    // 第 5 步：约 0.5 s 后发送首句
    welcome_at_ms_ = now_ms() + cfg_.welcome_delay_ms;
}

void AiSession::arm_no_response() {
    if (cfg_.timeout_to_human_sec <= 0 || state_ != AiSessionState::Active || farewell_) return;
    no_response_armed_ = true;
    no_response_deadline_ms_ = now_ms() + cfg_.timeout_to_human_sec * 1000LL;
}

void AiSession::clear_no_response() { no_response_armed_ = false; }

bool AiSession::uplink_allowed() const {
    return state_ == AiSessionState::Active && !farewell_;
}

bool AiSession::send_uplink_audio(const std::vector<uint8_t>& pcm) {
    if (!uplink_allowed() || pcm.empty()) return false;
    const std::vector<uint8_t> bytes =
        encode_frame(make_audio_frame(pcm, static_cast<uint32_t>(cfg_.sample_rate_to_server), 1));
    if (bytes.empty()) return false;
    transport_.send_binary(bytes);
    return true;
}

void AiSession::cancel_response() {
    if (state_ != AiSessionState::Active) return;
    clear_no_response();
    bot_speaking_ = false;
    bot_generating_ = false;
    const std::vector<uint8_t> bytes = encode_frame(make_interruption_frame());
    if (!bytes.empty()) transport_.send_binary(bytes);
    if (listener_) listener_->on_ai_barge_in();
}

void AiSession::complete_tool_call(const ToolCall& call, const Json& result) {
    if (state_ != AiSessionState::Active) return;
    // 立即回传成功结果（7.3.9 第 1 步）
    const std::string fn =
        call.raw_function_name.empty() ? call.function_name : call.raw_function_name;
    const std::string id = "msg_tool_result_" + std::to_string(++tool_result_seq_);
    send_rtvi(rtvi_tool_result(id, fn, call.tool_call_id, result));
}

void AiSession::begin_farewell(FarewellAction action, const std::string& target) {
    if (state_ != AiSessionState::Active || farewell_) {
        log("begin_farewell 忽略 state=" + std::string(to_string(state_)) +
            " farewell=" + (farewell_ ? "true" : "false"));
        return;
    }
    farewell_ = true;
    farewell_fired_ = false;
    farewell_audio_seen_ = false;
    farewell_bot_stopped_ = false;
    farewell_start_ms_ = now_ms();
    last_farewell_audio_ms_ = farewell_start_ms_;
    farewell_silence_deadline_ms_ = 0;
    farewell_action_ = action;
    farewell_target_ = target;
    clear_no_response();
    log("begin_farewell action=" +
        std::string(action == FarewellAction::Transfer ? "Transfer" : "HangUp"));
}

void AiSession::fire_farewell() {
    if (farewell_fired_) return;
    farewell_fired_ = true;
    farewell_ = false;
    farewell_silence_deadline_ms_ = 0;
    log("fire_farewell action=" +
        std::string(farewell_action_ == FarewellAction::Transfer ? "Transfer" : "HangUp"));
    if (listener_) listener_->on_ai_farewell_complete(farewell_action_, farewell_target_);
}

void AiSession::resume_after_failed_transfer() {
    farewell_ = false;
    farewell_fired_ = false;
    farewell_audio_seen_ = false;
    farewell_bot_stopped_ = false;
    farewell_silence_deadline_ms_ = 0;
}

void AiSession::handle_rtvi(const RtviMessage& msg) {
    const int64_t now = now_ms();
    const std::string& type = msg.type;
    if (type == "bot-ready") {
        if (bot_ready_) return;
        bot_ready_ = true;
        send_tools_and_schedule_welcome();
    } else if (type == "user-started-speaking") {
        clear_no_response();
        bot_speaking_ = false;
        if (listener_) listener_->on_ai_barge_in();
    } else if (type == "user-stopped-speaking") {
        arm_no_response();
    } else if (type == "user-transcription") {
        const std::string text = msg.data.at("text").str();
        const bool is_final = msg.data.at("final").as_bool(false);
        if (!text.empty() && listener_) listener_->on_ai_transcript("customer", text, is_final);
        if (is_final) arm_no_response();
    } else if (type == "user-llm-text") {
        // 调试信息
    } else if (type == "bot-llm-started") {
        bot_generating_ = true;
        bot_speaking_ = true;
        clear_no_response();
        if (listener_) listener_->on_ai_response_started();
    } else if (type == "bot-llm-text") {
        clear_no_response();
        const std::string text = msg.data.at("text").str();
        if (!text.empty() && listener_) listener_->on_ai_bot_text(text);
    } else if (type == "bot-llm-stopped") {
        bot_generating_ = false;
    } else if (type == "bot-transcription") {
        clear_no_response();
        const std::string text = msg.data.at("text").str();
        // 服务端可能对同一句回复重复下发 bot-transcription（如重新生成/播报），
        // 与上一句完全一致则跳过，避免转写重复。
        if (!text.empty() && text != last_bot_transcript_) {
            last_bot_transcript_ = text;
            if (listener_) listener_->on_ai_transcript("ai", text, true);
        }
    } else if (type == "bot-output") {
        clear_no_response();
        // 服务端对同一句 AI 回复常同时下发 bot-transcription 与 bot-output，
        // 内容相同；若与上一句转写一致则跳过，避免转写重复。
        const std::string text = msg.data.at("text").str();
        if (!text.empty() && text != last_bot_transcript_ && listener_) {
            listener_->on_ai_transcript("ai", text, true);
        }
    } else if (type == "bot-tts-started") {
        bot_tts_ = true;
    } else if (type == "bot-tts-stopped") {
        bot_tts_ = false;
    } else if (type == "bot-tts-text") {
        // TTS 实际朗读文本（日志）
    } else if (type == "bot-started-speaking") {
        bot_speaking_ = true;
        clear_no_response();
        if (listener_) listener_->on_ai_response_started();
    } else if (type == "bot-stopped-speaking") {
        bot_speaking_ = false;
        if (farewell_ && farewell_audio_seen_ && !farewell_fired_) {
            farewell_bot_stopped_ = true;
            farewell_silence_deadline_ms_ = now + cfg_.farewell_silence_ms;
        }
    } else if (type == "metrics") {
        // 指标透传（日志/遥测）
    } else if (type == "error") {
        const bool fatal = msg.data.at("fatal").as_bool(false);
        if (fatal) {
            const std::string detail = msg.data.at("error").str();
            std::string lower = detail;
            for (char& c : lower) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }
            const bool auth_failure =
                lower.find("authentication") != std::string::npos ||
                lower.find("unauthorized") != std::string::npos ||
                lower.find("api key") != std::string::npos ||
                lower.find("forbidden") != std::string::npos ||
                lower.find("401") != std::string::npos ||
                lower.find("403") != std::string::npos;
            if (!detail.empty()) log("AI 服务端错误: " + detail);
            if (listener_) listener_->on_ai_failed(auth_failure ? "unauthorized" : "fatal_error");
        }
    } else if (type == "llm-function-call") {
        ToolCall call;
        if (parse_tool_call(msg, call)) {
            if (listener_) listener_->on_ai_tool_call(call);
        }
    } else if (type == "server-response" || type == "error-response") {
        // 同步请求响应（当前流程无 pending 请求）
    }
}

void AiSession::on_transport_binary(const std::vector<uint8_t>& data) {
    PipecatFrame frame;
    if (!decode_frame(data.data(), data.size(), frame)) {
        log("忽略无法解析的 AI 帧");
        return;
    }
    const int64_t now = now_ms();
    switch (frame.kind) {
        case PipecatFrame::Kind::Message: {
            RtviMessage msg;
            if (parse_rtvi_json(frame.message_data, msg)) handle_rtvi(msg);
            break;
        }
        case PipecatFrame::Kind::Audio: {
            if (state_ != AiSessionState::Active) break;
            clear_no_response();  // 下行音频到达即视为 AI 已有响应
            if (first_audio_ms_ < 0 && ready_at_ms_ > 0) {
                first_audio_ms_ = static_cast<int>(std::max<int64_t>(0, now - ready_at_ms_));
            }
            if (farewell_) {
                farewell_audio_seen_ = true;
                last_farewell_audio_ms_ = now;
                if (farewell_bot_stopped_) {
                    farewell_silence_deadline_ms_ = now + cfg_.farewell_silence_ms;
                }
            }
            if (listener_) {
                listener_->on_ai_audio(frame.audio, static_cast<int>(frame.sample_rate),
                                       static_cast<int>(frame.num_channels));
            }
            break;
        }
        case PipecatFrame::Kind::Transcription:
            // 与 RTVI user-transcription 去重：以 RTVI 为主，忽略 protobuf TranscriptionFrame
            break;
        default:
            break;
    }
}

void AiSession::on_transport_closed(int code, const std::string& reason) {
    last_close_code_ = code;
    last_close_reason_ = reason;
    log("AI 传输关闭 code=" + std::to_string(code) + " reason=" + reason);
    if (state_ == AiSessionState::Idle || state_ == AiSessionState::Closed) return;
    in_flight_ = false;
    if (state_ == AiSessionState::Active) {
        handle_unexpected_close();
        return;
    }
    if (state_ == AiSessionState::Reconnecting) {
        if (reconnect_attempts_ < cfg_.ws_reconnect_max) {
            reconnect_at_ms_ = now_ms() + backoff_ms(reconnect_attempts_);
        } else {
            fail_session("backend_disconnected");
        }
        return;
    }
    // Connecting / Handshaking：若为重连尝试则按重连失败处理
    if (reconnect_attempts_ > 0) {
        if (reconnect_attempts_ < cfg_.ws_reconnect_max) {
            set_state(AiSessionState::Reconnecting);
            reconnect_at_ms_ = now_ms() + backoff_ms(reconnect_attempts_);
        } else {
            fail_session("backend_disconnected");
        }
        return;
    }
    fail_session("connect_failed");
}

void AiSession::tick(int64_t now_arg) {
    const int64_t now = now_arg > 0 ? now_arg : now_ms();
    switch (state_) {
        case AiSessionState::Connecting:
            if (in_flight_ && now - connect_start_ms_ >= cfg_.connect_timeout_ms) {
                handle_connect_failure();
            }
            break;
        case AiSessionState::Reconnecting:
            if (in_flight_) {
                if (now - connect_start_ms_ >= cfg_.connect_timeout_ms) handle_connect_failure();
            } else if (now >= reconnect_at_ms_) {
                start_reconnect_attempt();
            }
            break;
        case AiSessionState::Handshaking:
            if (!bot_ready_ && now >= bot_ready_deadline_ms_) {
                // 7.3.4 第 3 步：bot-ready 超时仅告警并继续
                log("等待 bot-ready 超时（10s），继续注册工具");
                bot_ready_ = true;
                send_tools_and_schedule_welcome();
            }
            if (tools_sent_ && !welcome_sent_ && now >= welcome_at_ms_) {
                welcome_sent_ = true;
                ready_at_ms_ = now;
                send_rtvi(rtvi_send_text(uuid_v4(), cfg_.first_sentence_text, true, true));
                set_state(AiSessionState::Active);
                // 重连成功：恢复计数
                reconnect_attempts_ = 0;
                if (listener_) listener_->on_ai_ready();
            }
            break;
        case AiSessionState::Active:
            if (no_response_armed_ && !bot_speaking_ && now >= no_response_deadline_ms_) {
                clear_no_response();
                if (listener_) listener_->on_ai_timeout_to_human();
            }
            if (farewell_ && !farewell_fired_) {
                if (!farewell_audio_seen_ &&
                    now - farewell_start_ms_ >= cfg_.farewell_no_audio_ms) {
                    // 2.0 s 内无任何下行音频：兜底直接执行动作
                    fire_farewell();
                } else if (farewell_audio_seen_ && farewell_bot_stopped_ &&
                           farewell_silence_deadline_ms_ > 0 &&
                           now >= farewell_silence_deadline_ms_) {
                    fire_farewell();
                } else if (farewell_audio_seen_ && !farewell_bot_stopped_ &&
                           now - last_farewell_audio_ms_ >= cfg_.farewell_no_audio_ms) {
                    // 收到音频但始终没有 bot-stopped-speaking：静默 2 s 兜底
                    fire_farewell();
                }
            }
            break;
        default:
            break;
    }
}

}  // namespace calldesk::ai
