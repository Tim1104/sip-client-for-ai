// SPDX-License-Identifier: GPL-3.0-or-later
// 音频桥（纯逻辑、无 I/O）：把 SIP 引擎媒体端口 tap 到的 PCM 与 AI 上下行音频编排成
// 1) 录音双声道（左=坐席本地麦 + AI 播报，右=客户远端）；
// 2) AI 上行（仅客户音频，按 20 ms 帧切好，PCM16LE）；
// 3) AI 下行（TTS 重采样到通话采样率，交给引擎注入远端并混入录音左声道）。
// 对应 PRD 7.3.10（音频、打断与延迟口径）与 7.2.3（录音管线）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "media/pcm_resampler.h"

namespace calldesk::media {

// 实时电平（0..1）：满幅 1 kHz 正弦 RMS≈23170 记作 1.0；用于通话页声波条驱动（PRD 6.2）
struct AudioLevels {
    float microphone = 0.0f;  // 本地麦克风（输入电平）
    float remote = 0.0f;      // 远端客户
    float ai = 0.0f;          // AI 播报下行
};

// 单路 PCM RMS 电平（0..1）
float pcm_rms_level(const int16_t* pcm, size_t n);

struct AudioBridgeConfig {
    int call_rate = 16000;    // SIP 会议桥 / 录音采样率（单声道）
    int ai_up_rate = 16000;   // 客户 → AI 上行采样率
    int ai_down_rate = 8000;  // AI → 客户下行默认采样率（帧自带采样率时以帧为准）
    int frame_ms = 20;        // AI 帧长（20 / 40 ms）
};

class AudioBridge {
public:
    explicit AudioBridge(const AudioBridgeConfig& cfg = {});

    void configure(const AudioBridgeConfig& cfg);
    const AudioBridgeConfig& config() const { return cfg_; }
    // 新通话 / 切换通话时清空全部缓冲与重采样状态
    void reset();
    // 通话未接通（保持/转接中）时丢弃 tap 与下行缓冲，避免恢复后突发
    void discard_pending();

    // SIP 引擎 tap 输入（call_rate 单声道 PCM16）
    void on_capture(const int16_t* pcm, size_t n);  // 本地麦克风（坐席）
    void on_remote(const int16_t* pcm, size_t n);   // 远端客户

    // AI 下行 TTS（服务端采样率；按帧传入，可每帧不同）
    void on_ai_downlink(const int16_t* pcm, size_t n, int sample_rate);
    // 打断播报：清空待注入远端的 AI 音频与录音侧 AI 缓冲
    void flush_ai();

    struct Output {
        std::vector<int16_t> rec_left;  // 与 rec_right 等长（call_rate）
        std::vector<int16_t> rec_right;
        std::vector<std::vector<uint8_t>> uplink;  // 20 ms PCM16LE @ ai_up_rate
        std::vector<int16_t> playback;             // 注入远端的 AI 音频（call_rate 单声道）
    };
    // 取出当前可落盘/可发送的数据（每次 tick 调用）
    Output pump();

    size_t capture_pending() const { return capture_pending_.size(); }
    size_t remote_pending() const { return remote_pending_.size(); }
    size_t playback_pending() const { return playback_pending_.size(); }
    size_t uplink_pending() const { return uplink_pending_.size(); }
    int downlink_rate() const { return down_rate_; }
    // 已切出的 AI 上行 20 ms 帧总数（测试/自检观测）
    int uplink_frames_out() const { return uplink_frames_out_; }
    // 最近一次输入块的电平（无新音频时保持上次值，界面侧自行衰减）
    const AudioLevels& levels() const { return levels_; }

private:
    void append_capture(const int16_t* pcm, size_t n);
    void append_remote(const int16_t* pcm, size_t n);

    AudioBridgeConfig cfg_;
    int up_rate_ = 16000;
    int down_rate_ = 8000;

    std::vector<int16_t> capture_pending_;       // 本地麦（call_rate）
    std::vector<int16_t> remote_pending_;        // 远端客户（call_rate）
    std::vector<int16_t> playback_pending_;      // AI 下行（call_rate，待注入远端）
    std::vector<int16_t> ai_record_pending_;     // AI 下行（call_rate，待混入录音左声道）
    std::vector<int16_t> uplink_resampled_;      // 客户音频重采样到 up_rate
    std::vector<int16_t> uplink_pending_;        // up_rate，待切帧

    PcmResampler up_resampler_{16000, 16000};
    PcmResampler down_resampler_{8000, 16000};
    int up_resampler_in_ = 16000;
    int down_resampler_in_ = 8000;
    int uplink_frames_out_ = 0;
    AudioLevels levels_;
};

}  // namespace calldesk::media
