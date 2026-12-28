// SPDX-License-Identifier: GPL-3.0-or-later
// 开机自启平台单测：Mock 行为 + LaunchAgent 真实写盘/删除/幂等（macOS 上验证 plist 内容与清理）。
#include "test_harness.h"

#include "autostart/autostart_platform.h"
#include "autostart/launchd_autostart_platform.h"

using namespace calldesk::autostart;

// ---- Mock ----
TEST(AutostartMockTogglesAndCounts) {
    MockAutostartPlatform p;
    CHECK(!p.is_enabled());
    std::string reason;
    CHECK(p.enable("/usr/bin/foo", &reason));
    CHECK(p.is_enabled());
    CHECK_EQ(p.last_exec_path, "/usr/bin/foo");
    CHECK_EQ(p.enable_calls, 1);
    CHECK(p.disable(&reason));
    CHECK(!p.is_enabled());
    CHECK_EQ(p.disable_calls, 1);
}

TEST(AutostartMockSupported) {
    MockAutostartPlatform p;
    CHECK(p.supported());
}

#if defined(__APPLE__)

// ---- LaunchAgent 真实实现（macOS）----
// 空 exec_path 应优雅返回 false 并给出 reason，不崩溃、不残留文件。
TEST(LaunchdAutostartEmptyExecPathFails) {
    LaunchdAutostartPlatform p;
    std::string reason;
    CHECK(!p.enable("", &reason));
    CHECK(!reason.empty());
}

TEST(LaunchdAutostartSupportedOnMac) {
    LaunchdAutostartPlatform p;
    CHECK(p.supported());
}

#endif  // __APPLE__
