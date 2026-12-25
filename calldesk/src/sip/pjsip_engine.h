// SPDX-License-Identifier: GPL-3.0-or-later
// 真实 SIP 引擎（PJSIP 2.14+ / pjsua2 封装，GPLv2-or-later）。
// 仅在启用 CALLDESK_HAVE_PJSIP 且 libpjsua2 可链接时编入；无 PJSIP 环境仍用 MockSipEngine。
// 所有 PJSIP 类型隐藏在 pjsip_engine.cpp 内，头文件不暴露 pjsua2 / PJSIP 头。
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "sip/sip_engine.h"

namespace calldesk::sip {

class PjsipEngine : public ISipEngine {
public:
    struct Impl;  // pjsua2 封装实现（定义在 .cpp，对调用方不透明）

    PjsipEngine();
    ~PjsipEngine() override;
    PjsipEngine(const PjsipEngine&) = delete;
    PjsipEngine& operator=(const PjsipEngine&) = delete;

    // pjsua 初始化是否成功（失败时 AppController 回退 MockSipEngine）
    bool ready() const;

    void set_listener(SipEventListener* listener) override;
    void set_audio_listener(SipAudioListener* listener) override;
    bool push_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) override;
    void flush_remote_audio(const std::string& call_id) override;
    void set_uplink_suppressed(const std::string& call_id, bool suppressed) override;
    bool send_dtmf(const std::string& call_id, const std::string& digits) override;
    std::vector<SipAudioDevice> audio_devices() const override;
    bool apply_audio_devices(const std::string& input_id, const std::string& output_id,
                             std::string* error = nullptr) override;
    bool start_audio_test(int duration_ms) override;
    SipAudioTestResult audio_test_result() const override;
    bool upsert_account(const Account& acc, const std::string& password) override;
    bool remove_account(const std::string& account_id) override;
    void set_account_enabled(const std::string& account_id, bool enabled) override;
    TestResult test_connection(const std::string& account_id) override;

    bool is_registered(const std::string& account_id) const override;
    bool has_registered_account() const override;
    RegRuntime registration(const std::string& account_id) const override;
    const Account* account(const std::string& account_id) const override;

    std::string dial(const std::string& account_id, const std::string& raw_number,
                     std::string* error) override;
    bool answer(const std::string& call_id) override;
    bool reject(const std::string& call_id) override;
    bool hangup(const std::string& call_id) override;
    bool set_hold(const std::string& call_id, bool hold) override;
    bool set_mute(const std::string& call_id, bool mute) override;
    bool blind_transfer(const std::string& call_id, const std::string& target) override;
    bool start_attended_transfer(const std::string& call_id, const std::string& target,
                                 std::string* error) override;
    bool complete_attended_transfer(const std::string& call_id) override;
    bool cancel_attended_transfer(const std::string& call_id) override;

    void tick(int64_t now_ms) override;
    const CallInfo* call(const std::string& call_id) const override;
    std::vector<CallInfo> calls() const override;
    int active_call_count() const override;

private:
    std::unique_ptr<Impl> impl_;
};

}  // namespace calldesk::sip
