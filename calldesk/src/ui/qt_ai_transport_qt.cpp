// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/qt_ai_transport_qt.h"

#include <QAbstractSocket>
#include <QNetworkRequest>
#include <QNetworkProxy>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

#include <cstdio>
#include <cstdlib>

#include "ai/ai_protocol.h"
#include "core/json.h"
#include "ui/net_proxy_qt.h"

namespace calldesk {

namespace {

bool net_debug() {
    static const bool on = std::getenv("CALLDESK_NET_DEBUG") != nullptr;
    return on;
}

}  // namespace

QtAiTransport::QtAiTransport() = default;

QtAiTransport::~QtAiTransport() { teardown(); }

void QtAiTransport::teardown() {
    if (ping_timer_) {
        ping_timer_->stop();
        ping_timer_ = nullptr;
    }
    if (ws_) {
        QObject::disconnect(ws_, nullptr, nullptr, nullptr);
        // 已断开/关闭中的套接字不再 abort，避免对未打开设备写入的 Qt 警告
        const auto st = ws_->state();
        if (st == QAbstractSocket::ConnectedState || st == QAbstractSocket::ConnectingState ||
            st == QAbstractSocket::HostLookupState) {
            ws_->abort();
        }
        ws_->deleteLater();
        ws_ = nullptr;
    }
    opened_ = false;
}

void QtAiTransport::emit_closed(int code, const std::string& reason) {
    if (closed_notified_) return;
    closed_notified_ = true;
    opened_ = false;
    if (net_debug()) {
        std::fprintf(stderr, "[ai-ws] closed code=%d reason=%s\n", code, reason.c_str());
    }
    Listener* l = listener_;
    if (l) l->on_transport_closed(code, reason);
}

void QtAiTransport::connect(const std::string& url,
                            const std::map<std::string, std::string>& headers) {
    teardown();
    ++connect_count_;
    closed_notified_ = false;
    awaiting_pong_ = false;
    opened_ = false;

    auto* ws = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest);
    ws_ = ws;
    const QNetworkProxy proxy = environment_proxy();
    if (proxy.type() == QNetworkProxy::HttpProxy) ws->setProxy(proxy);

    QNetworkRequest req{QUrl(QString::fromStdString(url))};
    for (const auto& kv : headers) {
        req.setRawHeader(QByteArray::fromStdString(kv.first),
                         QByteArray::fromStdString(kv.second));
    }
    req.setRawHeader("User-Agent", QByteArrayLiteral("CallDesk-AI") );

    if (net_debug()) {
        std::fprintf(stderr, "[ai-ws] connect #%d url=%s\n", connect_count_, url.c_str());
    }

    QObject::connect(ws, &QWebSocket::connected, ws, [this, ws]() {
        if (ws != ws_) return;
        opened_ = true;
        awaiting_pong_ = false;
        if (net_debug()) std::fprintf(stderr, "[ai-ws] connected\n");
        if (ping_timer_) ping_timer_->start(20000);
        Listener* l = listener_;
        if (l) l->on_transport_open();
    });

    QObject::connect(ws, &QWebSocket::binaryMessageReceived, ws, [this, ws](const QByteArray& msg) {
        if (ws != ws_) return;
        std::vector<uint8_t> bytes(msg.begin(), msg.end());
        if (net_debug()) {
            ai::PipecatFrame fr;
            if (ai::decode_frame(bytes.data(), bytes.size(), fr) &&
                fr.kind == ai::PipecatFrame::Kind::Message) {
                std::string d = fr.message_data.substr(0, 400);
                std::fprintf(stderr, "[ai-ws] recv msg %s\n", d.c_str());
            } else {
                std::fprintf(stderr, "[ai-ws] recv frame %zu bytes\n", bytes.size());
            }
        }
        Listener* l = listener_;
        if (l) l->on_transport_binary(bytes);
    });

    QObject::connect(ws, &QWebSocket::textMessageReceived, ws, [this, ws](const QString& text) {
        if (ws != ws_) return;
        handle_text_message(text);
    });

    QObject::connect(ws, &QWebSocket::pong, ws, [this, ws](quint64, const QByteArray&) {
        if (ws != ws_) return;
        awaiting_pong_ = false;
    });

    QObject::connect(ws, &QWebSocket::errorOccurred, ws,
                     [this, ws](QAbstractSocket::SocketError) {
        if (ws != ws_) return;
        const std::string err = ws->errorString().toStdString();
        if (net_debug()) std::fprintf(stderr, "[ai-ws] error: %s\n", err.c_str());
        // 连接期的错误：立即通知会话连接失败（之后 disconnected 不再重复通知）
        if (!opened_) {
            emit_closed(1006, err.empty() ? std::string("socket error") : err);
        }
    });

    QObject::connect(ws, &QWebSocket::disconnected, ws, [this, ws]() {
        if (ws != ws_) return;
        const int code = static_cast<int>(ws->closeCode());
        const std::string reason = ws->closeReason().toStdString().empty()
                                       ? ws->errorString().toStdString()
                                       : ws->closeReason().toStdString();
        emit_closed(code > 0 ? code : 1006, reason);
    });

    // 保活：每 20 s 发一次 ping，20 s 内无 pong 判定连接失效
    auto* timer = new QTimer(ws);
    ping_timer_ = timer;
    timer->setInterval(20000);
    QObject::connect(timer, &QTimer::timeout, ws, [this, ws]() {
        if (ws != ws_ || !opened_) return;
        if (awaiting_pong_) {
            ws->abort();
            emit_closed(1006, "pong timeout");
            return;
        }
        awaiting_pong_ = true;
        ws->ping();
    });
    // connected 后才开始计时：这里先停，connected 回调里 start
    timer->stop();
    // connected 回调中对 ping_timer_ 调用 start() 即可（上面已判断非空）

    ws->open(req);
}

void QtAiTransport::handle_text_message(const QString& text) {
    // 协议规定 RTVI 走 protobuf 二进制帧；但真实服务端可能直接发纯文本 JSON 事件，
    // 或发纯文本错误（如鉴权失败 / 业务拒绝），这里统一转换为 RTVI 帧。
    Json j;
    if (Json::parse(text.toStdString(), j) && j.is_object()) {
        const Json* label = j.find("label");
        if (label && label->is_string() && label->as_string() == "rtvi-ai") {
            const std::vector<uint8_t> bytes = ai::encode_frame(ai::make_message_frame(j));
            Listener* l = listener_;
            if (l) l->on_transport_binary(bytes);
            return;
        }
    }
    if (net_debug()) {
        std::fprintf(stderr, "[ai-ws] text: %s\n", text.toStdString().c_str());
    }
    Json data = Json::object();
    data["error"] = Json(text.toStdString());
    data["fatal"] = Json(true);
    const Json err = ai::make_rtvi("error", "", data);
    const std::vector<uint8_t> bytes = ai::encode_frame(ai::make_message_frame(err));
    Listener* l = listener_;
    if (l) l->on_transport_binary(bytes);
}

void QtAiTransport::send_binary(const std::vector<uint8_t>& data) {
    if (!ws_ || ws_->state() != QAbstractSocket::ConnectedState) return;
    if (data.empty()) return;
    if (net_debug()) {
        ai::PipecatFrame fr;
        if (ai::decode_frame(data.data(), data.size(), fr) &&
            fr.kind == ai::PipecatFrame::Kind::Message) {
            std::string d = fr.message_data.substr(0, 400);
            std::fprintf(stderr, "[ai-ws] send msg %s\n", d.c_str());
        } else {
            std::fprintf(stderr, "[ai-ws] send frame %zu bytes\n", data.size());
        }
    }
    ws_->sendBinaryMessage(
        QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size())));
}

void QtAiTransport::close(int code) {
    if (!ws_) return;
    if (ws_->state() == QAbstractSocket::ConnectedState) {
        ws_->close(static_cast<QWebSocketProtocol::CloseCode>(code), QString());
    } else {
        ws_->abort();
    }
}

}  // namespace calldesk
