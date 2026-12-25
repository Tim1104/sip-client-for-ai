// SPDX-License-Identifier: GPL-3.0-or-later
// SIP 适配层接口（PRD 3.1 / 7.1）。真实实现为 sip/pjsip_engine.cpp；无 PJSIP 时使用 MockSipEngine。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "sip/sip_types.h"

namespace calldesk::sip {

class SipEventListener {
public:
    virtual ~SipEventListener() = default;
    virtual void on_registration_changed(const std::string& account_id, const RegRuntime& rt) = 0;
    virtual void on_incoming_call(const CallInfo& call) = 0;
    virtual void on_call_state_changed(const CallInfo& call) = 0;
    virtual void on_transfer_progress(const std::string& call_id, TransferOutcome outcome,
                                      int sip_code, const std::string& target) = 0;
    // 咨询转被咨询方状态：Idle / Dialing / Ringing / Connected / Ended
    virtual void on_consult_state_changed(const std::string& call_id, CallState state,
                                          int sip_code) {
        (void)call_id;
        (void)state;
        (void)sip_code;
    }
};

// 媒体音频 tap 监听（PRD 7.2.3 / 7.3.10）：真实引擎从 pjmedia 会议桥端口取 PCM，
// 在引擎 tick()（主线程）中回调；采样率固定为会议桥时钟 16 kHz 单声道 PCM16。
class SipAudioListener {
public:
    virtual ~SipAudioListener() = default;
    // 本地麦克风（上行前、静音状态下的原始音频）
    virtual void on_sip_capture_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
        (void)call_id;
        (void)pcm;
        (void)samples;
    }
    // 远端客户音频（RTP 解码后）
    virtual void on_sip_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
        (void)call_id;
        (void)pcm;
        (void)samples;
    }
};

class ISipEngine {
public:
    virtual ~ISipEngine() = default;
    virtual void set_listener(SipEventListener* listener) = 0;

    // ---- 媒体音频（真实引擎实现；Mock 默认丢弃/无操作）----
    virtual void set_audio_listener(SipAudioListener* listener) { (void)listener; }
    // 向远端注入音频（AI TTS）：16 kHz 单声道 PCM16，引擎按 20 ms 节奏发往通话编码
    virtual bool push_remote_audio(const std::string& call_id, const int16_t* pcm, size_t samples) {
        (void)call_id;
        (void)pcm;
        (void)samples;
        return false;
    }
    // 打断播报：清空待注入远端的音频队列
    virtual void flush_remote_audio(const std::string& call_id) { (void)call_id; }
    // AI 接管期间抑制本地上行（本地麦不发给客户，但录音 tap 与用户静音互不影响）
    virtual void set_uplink_suppressed(const std::string& call_id, bool suppressed) {
        (void)call_id;
        (void)suppressed;
    }

    // 账号生命周期（密码仅在内存中交给 SIP 栈，不落库）
    virtual bool upsert_account(const Account& acc, const std::string& password) = 0;
    virtual bool remove_account(const std::string& account_id) = 0;
    virtual void set_account_enabled(const std::string& account_id, bool enabled) = 0;
    virtual TestResult test_connection(const std::string& account_id) = 0;

    virtual bool is_registered(const std::string& account_id) const = 0;
    virtual bool has_registered_account() const = 0;
    virtual RegRuntime registration(const std::string& account_id) const = 0;
    virtual const Account* account(const std::string& account_id) const = 0;

    // 呼叫控制
    virtual std::string dial(const std::string& account_id, const std::string& raw_number,
                             std::string* error) = 0;
    virtual bool answer(const std::string& call_id) = 0;
    virtual bool reject(const std::string& call_id) = 0;
    virtual bool hangup(const std::string& call_id) = 0;
    virtual bool set_hold(const std::string& call_id, bool hold) = 0;
    virtual bool set_mute(const std::string& call_id, bool mute) = 0;
    // 盲转（REFER）：结果通过 on_transfer_progress 回调（202→NOTIFY 成功/失败/超时）
    virtual bool blind_transfer(const std::string& call_id, const std::string& target) = 0;
    // 咨询转：保持主通话并呼叫目标；complete/cancel 结束咨询
    virtual bool start_attended_transfer(const std::string& call_id, const std::string& target,
                                         std::string* error) = 0;
    virtual bool complete_attended_transfer(const std::string& call_id) = 0;
    virtual bool cancel_attended_transfer(const std::string& call_id) = 0;

    virtual void tick(int64_t now_ms) = 0;
    virtual const CallInfo* call(const std::string& call_id) const = 0;
    virtual std::vector<CallInfo> calls() const = 0;
    virtual int active_call_count() const = 0;
};

}  // namespace calldesk::sip
