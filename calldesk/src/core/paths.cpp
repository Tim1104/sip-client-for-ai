// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/paths.h"

#include <cstdlib>
#include <string>

namespace calldesk::paths {
namespace {

std::string home_dir() {
    const char* home = std::getenv("HOME");
    if (home && *home) return home;
#ifdef _WIN32
    const char* profile = std::getenv("USERPROFILE");
    if (profile && *profile) return profile;
#endif
    return ".";
}

}  // namespace

std::string expand_home(const std::string& path) {
    if (path == "~") return home_dir();
    if (path.rfind("~/", 0) == 0) return home_dir() + path.substr(1);
    return path;
}

std::string data_dir() {
#if defined(_WIN32)
    const char* appdata = std::getenv("APPDATA");
    std::string base = (appdata && *appdata) ? appdata : home_dir();
    return base + "/CallDesk AI";
#elif defined(__APPLE__)
    return home_dir() + "/Library/Application Support/CallDesk AI";
#else
    return home_dir() + "/.local/share/calldesk";
#endif
}

std::string recordings_dir() { return home_dir() + "/CallDesk/recordings"; }

std::string logs_dir() {
#if defined(_WIN32)
    return data_dir() + "/logs";
#elif defined(__APPLE__)
    return home_dir() + "/Library/Logs/CallDesk AI";
#else
    return data_dir() + "/logs";
#endif
}

std::string keychain_fallback_path() { return data_dir() + "/secrets.json"; }

}  // namespace calldesk::paths
