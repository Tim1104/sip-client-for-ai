// SPDX-License-Identifier: GPL-3.0-or-later
// macOS LaunchAgent 开机自启实现（PRD 6.10.4）。
#pragma once

#include <string>

#include "autostart/autostart_platform.h"

namespace calldesk::autostart {

class LaunchdAutostartPlatform : public IAutostartPlatform {
public:
    bool enable(const std::string& exec_path, std::string* reason = nullptr) override;
    bool disable(std::string* reason = nullptr) override;
    bool is_enabled() const override;
    bool supported() const override;
};

}  // namespace calldesk::autostart
