// SPDX-License-Identifier: GPL-3.0-or-later
// macOS LaunchAgent 开机自启实现：在 ~/Library/LaunchAgents 写/删
// com.calldesk.calldesk.plist，以 RunAtLoad 让 launchd 在用户登录后拉起客户端。
// 仅依赖 std::filesystem（纯 C++17），不依赖 Qt，可随 calldesk_core 一起构建与单测。
// Windows（注册表 Run）与 Linux（XDG autostart）未实现：enable 返回 false 并注明 reason。
#include "autostart/launchd_autostart_platform.h"

#include <filesystem>
#include <fstream>

namespace calldesk::autostart {

namespace fs = std::filesystem;

namespace {

// plist 标签与文件名（稳定，便于识别与清理）
constexpr const char* kLabel = "com.calldesk.calldesk";
constexpr const char* kFileName = "com.calldesk.calldesk.plist";

std::string home_dir() {
    const char* h = std::getenv("HOME");
    if (h && *h) return h;
    return {};
}

fs::path launch_agents_dir() {
    const std::string h = home_dir();
    if (h.empty()) return {};
    return fs::path(h) / "Library" / "LaunchAgents";
}

fs::path plist_path() {
    const fs::path d = launch_agents_dir();
    if (d.empty()) return {};
    return d / kFileName;
}

// 极简 XML 转义（仅处理会破坏 XML 结构的字符；路径中通常不含这些，保守转义）
std::string xml_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (const char c : in) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c; break;
        }
    }
    return out;
}

}  // namespace

#if defined(__APPLE__)

bool LaunchdAutostartPlatform::enable(const std::string& exec_path, std::string* reason) {
    if (exec_path.empty()) {
        if (reason) *reason = "empty_exec_path";
        return false;
    }
    const fs::path dir = launch_agents_dir();
    if (dir.empty()) {
        if (reason) *reason = "no_home_dir";
        return false;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        if (reason) *reason = "mkdir_failed:" + ec.message();
        return false;
    }
    std::ofstream ofs(plist_path().string(), std::ios::trunc);
    if (!ofs) {
        if (reason) *reason = "plist_open_failed";
        return false;
    }
    // RunAtLoad：登录即运行；KeepAlive 关闭（避免用户退出后又被拉起，行为更符合预期）。
    ofs << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
           "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        << "<plist version=\"1.0\">\n"
        << "<dict>\n"
        << "  <key>Label</key><string>" << kLabel << "</string>\n"
        << "  <key>ProgramArguments</key>\n"
        << "  <array>\n"
        << "    <string>" << xml_escape(exec_path) << "</string>\n"
        << "  </array>\n"
        << "  <key>RunAtLoad</key><true/>\n"
        << "  <key>ProcessType</key><string>Interactive</string>\n"
        << "</dict>\n"
        << "</plist>\n";
    ofs.flush();
    if (!ofs.good()) {
        if (reason) *reason = "plist_write_failed";
        return false;
    }
    return true;
}

bool LaunchdAutostartPlatform::disable(std::string* reason) {
    const fs::path p = plist_path();
    if (p.empty()) {
        if (reason) *reason = "no_home_dir";
        return false;
    }
    std::error_code ec;
    if (!fs::exists(p, ec)) return true;  // 已不存在，视为已关闭
    if (!fs::remove(p, ec)) {
        if (reason) *reason = "remove_failed:" + ec.message();
        return false;
    }
    return true;
}

bool LaunchdAutostartPlatform::is_enabled() const {
    const fs::path p = plist_path();
    if (p.empty()) return false;
    std::error_code ec;
    return fs::exists(p, ec);
}

bool LaunchdAutostartPlatform::supported() const { return true; }

#else  // 非 macOS：未实现

bool LaunchdAutostartPlatform::enable(const std::string& /*exec_path*/, std::string* reason) {
    if (reason) *reason = "unsupported_platform";
    return false;
}
bool LaunchdAutostartPlatform::disable(std::string* reason) {
    if (reason) *reason = "unsupported_platform";
    return false;
}
bool LaunchdAutostartPlatform::is_enabled() const { return false; }
bool LaunchdAutostartPlatform::supported() const { return false; }

#endif

}  // namespace calldesk::autostart
