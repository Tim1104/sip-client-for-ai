// SPDX-License-Identifier: GPL-3.0-or-later
// 脚本化 AI 传输层（Mock）：不连接真实 WebSocket，按 7.3.4 时序应答握手与欢迎语，
// 供离线演示与「无 AI 平台」环境验证 UI 链路。真实环境由 Qt WebSocket 适配器替换。
#pragma once

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ai/ai_protocol.h"
#include "ai/ai_session.h"

namespace calldesk::ai {

// 延迟任务队列：由应用主循环 pump()，避免在 send_binary 内同步重入会话
struct DeferredQueue {
    struct Item {
        const void* owner = nullptr;
        std::function<void()> fn;
    };
    std::deque<Item> items;

    void post(const void* owner, std::function<void()> fn) { items.push_back({owner, std::move(fn)}); }
    void erase(const void* owner) {
        for (auto it = items.begin(); it != items.end();) {
            if (it->owner == owner) it = items.erase(it);
            else ++it;
        }
    }
    void pump(int max_steps = 200) {
        for (int i = 0; i < max_steps && !items.empty(); ++i) {
            Item item = std::move(items.front());
            items.pop_front();
            if (item.fn) item.fn();
        }
    }
};

class ScriptedAiTransport : public IAiTransport {
public:
    explicit ScriptedAiTransport(std::shared_ptr<DeferredQueue> queue,
                                 std::string welcome = "您好，这里是云栖客服中心，请问有什么可以帮您？");
    ~ScriptedAiTransport() override;

    void set_listener(Listener* l) override { listener_ = l; }
    void connect(const std::string& url, const std::map<std::string, std::string>& headers) override;
    void send_binary(const std::vector<uint8_t>& data) override;
    void close(int code) override;

    int connect_count() const { return connect_count_; }
    bool server_closed() const { return server_closed_; }
    // 模拟服务端异常断开（演示重连/失败回退）
    void simulate_server_close(int code = 1006, const std::string& reason = "abnormal");

private:
    void reply(const Json& rtvi);

    std::shared_ptr<DeferredQueue> queue_;
    std::string welcome_;
    Listener* listener_ = nullptr;
    bool closed_ = false;
    bool server_closed_ = false;
    int connect_count_ = 0;
};

}  // namespace calldesk::ai
