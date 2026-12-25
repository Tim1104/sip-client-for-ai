// SPDX-License-Identifier: GPL-3.0-or-later
// 真实遥测 HTTPS 适配器（PRD 7.4）：用 Qt Network 实现 telemetry::IRelayHttp。
// 只做单次请求-响应并映射为 RelayHttpResponse（status 0 = 网络错误/超时）；
// 不跟随重定向、不打印请求头（含节点令牌）与响应体。
#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QString>

#include <map>
#include <string>

#include "telemetry/relay_service.h"

namespace calldesk {

class QtRelayHttp : public telemetry::IRelayHttp {
public:
    // timeout_ms <= 0 时取环境变量 RELAY_HTTP_TIMEOUT_SECONDS（默认 15 秒）
    explicit QtRelayHttp(int timeout_ms = 0);
    ~QtRelayHttp() override;

    telemetry::RelayHttpResponse post(
        const std::string& url, const std::string& body,
        const std::map<std::string, std::string>& headers) override;
    telemetry::RelayHttpResponse get(
        const std::string& url, const std::map<std::string, std::string>& headers) override;

private:
    telemetry::RelayHttpResponse exec(const QByteArray& method, const std::string& url,
                                      const std::string& body,
                                      const std::map<std::string, std::string>& headers);

    QNetworkAccessManager nam_;
    int timeout_ms_ = 15000;
};

}  // namespace calldesk
