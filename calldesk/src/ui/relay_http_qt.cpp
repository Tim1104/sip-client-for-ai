// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/relay_http_qt.h"

#include <QEventLoop>
#include <cstdio>
#include <cstdlib>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

#include "app/about_info.h"

namespace calldesk {

QtRelayHttp::QtRelayHttp(int timeout_ms) {
    if (timeout_ms > 0) {
        timeout_ms_ = timeout_ms;
    } else {
        bool ok = false;
        const int env = qEnvironmentVariableIntValue("RELAY_HTTP_TIMEOUT_SECONDS", &ok);
        timeout_ms_ = (ok && env > 0) ? env * 1000 : 15000;
    }
}

QtRelayHttp::~QtRelayHttp() = default;

telemetry::RelayHttpResponse QtRelayHttp::post(
    const std::string& url, const std::string& body,
    const std::map<std::string, std::string>& headers) {
    return exec(QByteArrayLiteral("POST"), url, body, headers);
}

telemetry::RelayHttpResponse QtRelayHttp::get(
    const std::string& url, const std::map<std::string, std::string>& headers) {
    return exec(QByteArrayLiteral("GET"), url, std::string(), headers);
}

telemetry::RelayHttpResponse QtRelayHttp::exec(
    const QByteArray& method, const std::string& url, const std::string& body,
    const std::map<std::string, std::string>& headers) {
    telemetry::RelayHttpResponse out;
    const QUrl target(QString::fromStdString(url));
    if (!target.isValid() || target.scheme().isEmpty()) {
        out.status = 0;
        out.error = "network";
        return out;
    }
    QNetworkRequest req(target);
    // 遥测不跟随重定向：3xx 原样回传，由 RelayService 判定为失败并重试
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::ManualRedirectPolicy);
    for (const auto& kv : headers) {
        req.setRawHeader(QByteArray::fromStdString(kv.first), QByteArray::fromStdString(kv.second));
    }
    req.setRawHeader("User-Agent", QByteArrayLiteral("CallDesk-AI/") + QByteArrayLiteral(CALLDESK_VERSION));

    QNetworkReply* reply = nullptr;
    if (method == QByteArrayLiteral("POST")) {
        req.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
        reply = nam_.post(req, QByteArray::fromStdString(body));
    } else {
        reply = nam_.get(req);
    }
    if (!reply) {
        out.status = 0;
        out.error = "network";
        return out;
    }

    bool timed_out = false;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        timed_out = true;
        reply->abort();
        loop.quit();
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    timer.start(timeout_ms_);
    if (!reply->isFinished()) loop.exec(QEventLoop::ExcludeUserInputEvents);
    timer.stop();

    const int http_status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (http_status > 0) {
        out.status = http_status;
        out.body = reply->readAll().toStdString();
        out.retry_after = reply->rawHeader("Retry-After").toStdString();
    } else {
        out.status = 0;
        const QNetworkReply::NetworkError e = reply->error();
        out.error = (timed_out || e == QNetworkReply::TimeoutError ||
                     e == QNetworkReply::OperationCanceledError)
                        ? "timeout"
                        : "network";
    }
    reply->deleteLater();
    if (std::getenv("CALLDESK_NET_DEBUG")) {
        std::string snippet = out.body.substr(0, 400);
        std::fprintf(stderr, "[net] %s %s -> status=%d error=%s body=%s\nreq=%s\n", method.constData(),
                     url.c_str(), out.status, out.error.c_str(), snippet.c_str(),
                     body.size() > 1200 ? body.substr(0, 1200).c_str() : body.c_str());
    }
    return out;
}

}  // namespace calldesk
