// SPDX-License-Identifier: GPL-3.0-or-later
// 网络代理辅助：把 HTTPS_PROXY / HTTP_PROXY / ALL_PROXY 环境变量映射为 Qt 应用级代理，
// 供 QNetworkAccessManager（遥测 HTTPS）与 QWebSocket（AI WebSocket）共用。
#pragma once

#include <QNetworkProxy>

namespace calldesk {

// 解析环境变量中的 HTTP 代理；未配置返回 DefaultProxy（type()==QNetworkProxy::DefaultProxy）
QNetworkProxy environment_proxy();

// 配置全进程默认代理：有环境变量则显式设置，否则使用系统代理配置
void apply_environment_proxy();

}  // namespace calldesk
