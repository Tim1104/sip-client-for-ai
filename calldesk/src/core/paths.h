// SPDX-License-Identifier: GPL-3.0-or-later
// 平台默认目录（数据 / 录音 / 日志），遵循 PRD 6.6 / 6.10.7 的三平台约定
#pragma once

#include <string>

namespace calldesk::paths {

// macOS: ~/Library/Application Support/CallDesk AI
// Windows: %APPDATA%/CallDesk AI
// Linux: ~/.local/share/calldesk
std::string data_dir();

// 录音目录：~/CallDesk/recordings（PRD 6.6 / 6.10.2）
std::string recordings_dir();

// macOS: ~/Library/Logs/CallDesk AI；Windows: %APPDATA%/CallDesk AI/logs；Linux: ~/.local/share/calldesk/logs
std::string logs_dir();

std::string keychain_fallback_path();

// 展开 ~ 前缀
std::string expand_home(const std::string& path);

}  // namespace calldesk::paths
