// SPDX-License-Identifier: GPL-3.0-or-later
// 开机自启平台抽象（PRD 6.10.4）：把「登录后自动运行并注册所有已启用线路」抽象为
// 平台无关的 enable/disable/is_enabled 三元操作。macOS 用 LaunchAgent 实现，Windows/Linux
// 分别预留注册表 Run / XDG autostart（当前平台不支持时返回 false 并给出 reason）。
// 客户端（AppController）只依赖本接口，测试用 Mock；真实平台在 main_qt 装配。
#pragma once

#include <string>

namespace calldesk::autostart {

class IAutostartPlatform {
public:
    virtual ~IAutostartPlatform() = default;
    // 开启开机自启；成功返回 true。exec_path 为自启要运行的命令（可执行文件路径）。
    virtual bool enable(const std::string& exec_path, std::string* reason = nullptr) = 0;
    // 关闭开机自启。
    virtual bool disable(std::string* reason = nullptr) = 0;
    // 当前是否已注册为开机自启。
    virtual bool is_enabled() const = 0;
    // 平台是否支持开机自启（用于设置页置灰/提示；当前只实现 macOS）。
    virtual bool supported() const = 0;
};

// 测试 / 无实现场景的 Mock：仅记录调用，不落盘。
class MockAutostartPlatform : public IAutostartPlatform {
public:
    bool enabled = false;
    std::string last_exec_path;
    int enable_calls = 0;
    int disable_calls = 0;

    bool enable(const std::string& exec_path, std::string* reason) override {
        (void)reason;
        ++enable_calls;
        last_exec_path = exec_path;
        enabled = true;
        return true;
    }
    bool disable(std::string* reason) override {
        (void)reason;
        ++disable_calls;
        enabled = false;
        return true;
    }
    bool is_enabled() const override { return enabled; }
    bool supported() const override { return true; }
};

}  // namespace calldesk::autostart
