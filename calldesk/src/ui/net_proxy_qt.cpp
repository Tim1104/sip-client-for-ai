// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/net_proxy_qt.h"

#include <QByteArray>
#include <QNetworkProxyFactory>
#include <QString>
#include <QUrl>

namespace calldesk {

namespace {

QNetworkProxy parse_proxy_env(const char* name) {
    QByteArray raw = qgetenv(name).trimmed();
    if (raw.isEmpty()) return QNetworkProxy();
    QString text = QString::fromUtf8(raw);
    if (!text.contains(QStringLiteral("://"))) text.prepend(QStringLiteral("http://"));
    const QUrl url(text);
    if (url.host().isEmpty()) return QNetworkProxy();
    int port = url.port();
    if (port <= 0) port = 80;
    QNetworkProxy proxy(QNetworkProxy::HttpProxy, url.host(), static_cast<quint16>(port));
    if (!url.userName().isEmpty()) proxy.setUser(url.userName());
    if (!url.password().isEmpty()) proxy.setPassword(url.password());
    return proxy;
}

}  // namespace

QNetworkProxy environment_proxy() {
    for (const char* var : {"https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY", "http_proxy",
                            "HTTP_PROXY"}) {
        const QNetworkProxy p = parse_proxy_env(var);
        if (p.type() == QNetworkProxy::HttpProxy) return p;
    }
    return QNetworkProxy();
}

void apply_environment_proxy() {
    const QNetworkProxy proxy = environment_proxy();
    if (proxy.type() == QNetworkProxy::HttpProxy) {
        QNetworkProxy::setApplicationProxy(proxy);
    } else {
        // 未显式配置环境变量时，遵循系统代理设置（macOS 系统偏好 / Windows IE 设置等）
        QNetworkProxyFactory::setUseSystemConfiguration(true);
    }
}

}  // namespace calldesk
