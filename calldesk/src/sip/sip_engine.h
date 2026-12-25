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

// 音频设备条目（PRD 6.10.1）：id="default" 表示跟随系统默认，其余为引擎设备编号
struct SipAudioDevice {
    std::string id;
    std::string name;
    bool has_input = false;
    bool has_output = false;
    bool is_default = false;
};

// 设备回环自检状态（PRD 6.10.1：播放测试音并录制 3 s，给出电平提示）
enum class AudioTestState { Idle = 0, Running = 1, Done = 2, Failed = 3 };

struct SipAudioTestResult {
    AudioTestState state = AudioTestState::Idle;
    int input_level_permille = -1;  // 0–1000（采集到的回环电平）；-1 表示尚未测得
    bool output_played = false;     // 是否已向扬声器输出测试音
    std::string error;
};

class ISipEngine {
public:
    virtual ~ISipEngine() = default;
    virtual void set_listener(SipEventListener* listener) = 0;

    // ---- 音频设备（PRD 6.10.1；默认实现仅提供系统默认设备）----
    virtual std::vector<SipAudioDevice> audio_devices() const {
        return {SipAudioDevice{"default", "系统默认设备", true, true, true}};
    }
    // 选择输入/输出设备（id 为 audio_devices() 里的 id；空/"default" 跟随系统默认）
    virtual bool apply_audio_devices(const std::string& input_id, const std::string& output_id,
                                     std::string* error = nullptr) {
        (void)input_id;
        (void)output_id;
        if (error) *error = "当前 SIP 引擎不支持设备选择";
        return false;
    }
    // 启动回环自检（异步，由 tick 推进）；结果用 audio_test_result() 查询
    virtual bool start_audio_test(int duration_ms) {
        (void)duration_ms;
        return false;
    }
    virtual SipAudioTestResult audio_test_result() const { return {}; }

    // ---- DTMF（PRD 3.1：telephone-event/RFC 2833 优先，失败回退 SIP INFO）----
    virtual bool send_dtmf(const std::string& call_id, const std::string& digits) {
        (void)call_id;
        (void)digits;
        return false;
    }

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
