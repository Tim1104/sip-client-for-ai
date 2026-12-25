// SPDX-License-Identifier: GPL-3.0-or-later
// 设计 tokens（PRD 5.1，与原型 :root 一致）与三平台窗口常量（PRD 5.4）
#pragma once

#include <map>
#include <string>

namespace calldesk::theme {

struct Token {
    const char* name;
    const char* value;
};

// 与 PRD 5.1 表逐项一致；UI 生成 QSS / QML 颜色时只读本表
const std::map<std::string, std::string>& tokens();
std::string color(const std::string& token_name);

constexpr int kSidebarWidth = 216;
constexpr int kTopbarHeight = 62;
constexpr int kTitlebarHeight = 38;
constexpr int kRadiusCard = 14;
constexpr int kRadiusSmall = 10;
constexpr int kWindowMinWidth = 1180;
constexpr int kWindowMinHeight = 760;
constexpr int kWindowBaseWidth = 1380;
constexpr int kWindowBaseHeight = 848;

// 平台窗口标题栏风格（生产按实际系统生效）
enum class OsStyle { MacOS, Windows, Ubuntu };
OsStyle current_os_style();

}  // namespace calldesk::theme
