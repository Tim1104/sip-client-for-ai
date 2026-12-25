// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/theme.h"

namespace calldesk::theme {

const std::map<std::string, std::string>& tokens() {
    static const std::map<std::string, std::string> kTokens = {
        {"--navy", "#0E1A2B"},
        {"--navy-2", "#15253C"},
        {"--bg", "#F3F6FB"},
        {"--card", "#FFFFFF"},
        {"--line", "#E5EAF2"},
        {"--line-strong", "#D3DCE9"},
        {"--text", "#16233A"},
        {"--text-2", "#5A6B83"},
        {"--text-3", "#8B99AD"},
        {"--primary", "#2563EB"},
        {"--primary-hover", "#1D4FD7"},
        {"--primary-weak", "#EAF1FF"},
        {"--primary-line", "#C7D9FF"},
        {"--ai", "#6D4AFF"},
        {"--ai-hover", "#5B39EE"},
        {"--ai-weak", "#F0ECFF"},
        {"--ai-line", "#D9CEFF"},
        {"--green", "#12A150"},
        {"--green-weak", "#E7F7EE"},
        {"--green-line", "#BFE8CF"},
        {"--amber", "#C77700"},
        {"--amber-weak", "#FFF4DF"},
        {"--amber-line", "#F5D9A8"},
        {"--red", "#E03131"},
        {"--red-weak", "#FDEBEC"},
        {"--red-line", "#F8C9CC"},
        {"--teal", "#0E9384"},
        {"--teal-weak", "#E4F6F4"},
    };
    return kTokens;
}

std::string color(const std::string& token_name) {
    auto it = tokens().find(token_name);
    return it == tokens().end() ? std::string() : it->second;
}

OsStyle current_os_style() {
#if defined(__APPLE__)
    return OsStyle::MacOS;
#elif defined(_WIN32)
    return OsStyle::Windows;
#else
    return OsStyle::Ubuntu;
#endif
}

}  // namespace calldesk::theme
