// SPDX-License-Identifier: GPL-3.0-or-later
// 真实 Pipecat Realtime WebSocket 传输（PRD 7.3）：基于 Qt WebSockets 实现 ai::IAiTransport。
// 二进制帧为 Pipecat Protobuf（ai/ai_protocol.*，字段与 pipecat frames.proto 一致）；
// 文本帧按协议忽略，但服务端以文本帧返回错误信息时转成 RTVI fatal error 帧交给会话状态机处理。
#pragma once

#include <QString>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ai/ai_session.h"

class QTimer;
class QWebSocket;

namespace calldesk {

class QtAiTransport : public ai::IAiTransport {
public:
    QtAiTransport();
    ~QtAiTransport() override;

    void set_listener(Listener* listener) override { listener_ = listener; }
    void connect(const std::string& url,
                 const std::map<std::string, std::string>& headers) override;
    void send_binary(const std::vector<uint8_t>& data) override;
    void close(int code) override;

    // 测试/诊断观测
    int connect_count() const { return connect_count_; }
    bool handshake_ok() const { return opened_; }

private:
    void teardown();
    void emit_closed(int code, const std::string& reason);
    void handle_text_message(const QString& text);

    Listener* listener_ = nullptr;
    QWebSocket* ws_ = nullptr;
    QTimer* ping_timer_ = nullptr;
    int connect_count_ = 0;
    bool opened_ = false;
    bool closed_notified_ = false;
    bool awaiting_pong_ = false;
};

}  // namespace calldesk
