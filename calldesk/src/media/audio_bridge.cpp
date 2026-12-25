// SPDX-License-Identifier: GPL-3.0-or-later
// 音频桥实现：录音双声道配对、AI 上行切帧、AI 下行重采样与打断清空（PRD 7.3.10 / 7.2.3）。
#include "media/audio_bridge.h"

#include <algorithm>
#include <cmath>

namespace calldesk::media {
namespace {

// 满幅正弦 RMS ≈ 23170（16-bit 满幅 32768 / √2）记作 1.0
constexpr double kFullScaleSineRms = 23170.0;

// 单路缓冲上限：约 2 秒（16 kHz），防止对端异常停止时无限增长
constexpr size_t kMaxPendingSamples = 16000 * 2;

void keep_tail(std::vector<int16_t>& v, size_t max_samples) {
    if (v.size() > max_samples) v.erase(v.begin(), v.begin() + (v.size() - max_samples));
}

}  // namespace

float pcm_rms_level(const int16_t* pcm, size_t n) {
    if (!pcm || n == 0) return 0.0f;
    double sum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(pcm[i]);
        sum += v * v;
    }
    const double rms = std::sqrt(sum / static_cast<double>(n));
    const double lvl = rms / kFullScaleSineRms;
    return static_cast<float>(std::min(1.0, lvl));
}

AudioBridge::AudioBridge(const AudioBridgeConfig& cfg) { configure(cfg); }

void AudioBridge::configure(const AudioBridgeConfig& cfg) {
    cfg_ = cfg;
    if (cfg_.call_rate <= 0) cfg_.call_rate = 16000;
    if (cfg_.ai_up_rate <= 0) cfg_.ai_up_rate = 16000;
    if (cfg_.ai_down_rate <= 0) cfg_.ai_down_rate = 8000;
    if (cfg_.frame_ms != 20 && cfg_.frame_ms != 40) cfg_.frame_ms = 20;
    up_rate_ = cfg_.ai_up_rate;
    down_rate_ = cfg_.ai_down_rate;
    if (up_resampler_in_ != cfg_.call_rate || up_resampler_.out_rate() != up_rate_) {
        up_resampler_ = PcmResampler(cfg_.call_rate, up_rate_);
        up_resampler_in_ = cfg_.call_rate;
    }
    if (down_resampler_in_ != down_rate_ || down_resampler_.out_rate() != cfg_.call_rate) {
        down_resampler_ = PcmResampler(down_rate_, cfg_.call_rate);
        down_resampler_in_ = down_rate_;
    }
    reset();
}

void AudioBridge::reset() {
    uplink_frames_out_ = 0;
    capture_pending_.clear();
    remote_pending_.clear();
    playback_pending_.clear();
    ai_record_pending_.clear();
    uplink_resampled_.clear();
    uplink_pending_.clear();
    up_resampler_.reset();
    down_resampler_.reset();
    levels_ = AudioLevels{};
}

void AudioBridge::discard_pending() {
    capture_pending_.clear();
    remote_pending_.clear();
    playback_pending_.clear();
    ai_record_pending_.clear();
    uplink_resampled_.clear();
    uplink_pending_.clear();
    up_resampler_.reset();
    down_resampler_.reset();
}

void AudioBridge::append_capture(const int16_t* pcm, size_t n) {
    if (!pcm || n == 0) return;
    capture_pending_.insert(capture_pending_.end(), pcm, pcm + n);
    keep_tail(capture_pending_, kMaxPendingSamples);
}

void AudioBridge::append_remote(const int16_t* pcm, size_t n) {
    if (!pcm || n == 0) return;
    remote_pending_.insert(remote_pending_.end(), pcm, pcm + n);
    keep_tail(remote_pending_, kMaxPendingSamples);
    // 客户音频重采样到 AI 上行采样率，待 pump 切 20ms 帧
    up_resampler_.process(pcm, n, uplink_resampled_);
    keep_tail(uplink_resampled_, kMaxPendingSamples);
}

void AudioBridge::on_capture(const int16_t* pcm, size_t n) {
    append_capture(pcm, n);
    if (pcm && n > 0) levels_.microphone = pcm_rms_level(pcm, n);
}

void AudioBridge::on_remote(const int16_t* pcm, size_t n) {
    append_remote(pcm, n);
    if (pcm && n > 0) levels_.remote = pcm_rms_level(pcm, n);
}

void AudioBridge::on_ai_downlink(const int16_t* pcm, size_t n, int sample_rate) {
    if (!pcm || n == 0) return;
    levels_.ai = pcm_rms_level(pcm, n);
    if (sample_rate <= 0) sample_rate = down_rate_;
    if (sample_rate != down_resampler_.in_rate() || cfg_.call_rate != down_resampler_.out_rate()) {
        down_resampler_.set_rates(sample_rate, cfg_.call_rate);
    }
    std::vector<int16_t> resampled;
    resampled.reserve(n * std::max(1, cfg_.call_rate / sample_rate) + 2);
    down_resampler_.process(pcm, n, resampled);
    if (resampled.empty()) return;
    playback_pending_.insert(playback_pending_.end(), resampled.begin(), resampled.end());
    ai_record_pending_.insert(ai_record_pending_.end(), resampled.begin(), resampled.end());
    keep_tail(playback_pending_, kMaxPendingSamples);
    keep_tail(ai_record_pending_, kMaxPendingSamples);
}

void AudioBridge::flush_ai() {
    playback_pending_.clear();
    ai_record_pending_.clear();
    down_resampler_.reset();
    levels_.ai = 0.0f;
}

AudioBridge::Output AudioBridge::pump() {
    Output out;

    // 1) 录音双声道：以远端缓冲为时钟，左声道 = 本地麦 + AI 播报（饱和混合）
    if (!remote_pending_.empty()) {
        const size_t n = remote_pending_.size();
        out.rec_right = remote_pending_;
        remote_pending_.clear();
        out.rec_left.assign(n, 0);
        const size_t mc = std::min(n, capture_pending_.size());
        if (mc > 0) {
            std::copy(capture_pending_.begin(), capture_pending_.begin() + mc, out.rec_left.begin());
            capture_pending_.erase(capture_pending_.begin(), capture_pending_.begin() + mc);
        }
        const size_t ma = std::min(n, ai_record_pending_.size());
        for (size_t i = 0; i < ma; ++i) {
            out.rec_left[i] = sat_add_i16(out.rec_left[i], ai_record_pending_[i]);
        }
        if (ma > 0) ai_record_pending_.erase(ai_record_pending_.begin(), ai_record_pending_.begin() + ma);
        keep_tail(capture_pending_, kMaxPendingSamples);
    }

    // 2) AI 上行：按 frame_ms 切帧（PCM16LE 单声道）
    const size_t up_frame =
        static_cast<size_t>(up_rate_) * static_cast<size_t>(cfg_.frame_ms) / 1000;  // 采样数
    if (up_frame > 0) {
        while (uplink_pending_.size() + uplink_resampled_.size() >= up_frame) {
            if (uplink_pending_.size() < up_frame) {
                const size_t need = up_frame - uplink_pending_.size();
                const size_t take = std::min(need, uplink_resampled_.size());
                uplink_pending_.insert(uplink_pending_.end(), uplink_resampled_.begin(),
                                       uplink_resampled_.begin() + take);
                uplink_resampled_.erase(uplink_resampled_.begin(), uplink_resampled_.begin() + take);
            }
            if (uplink_pending_.size() < up_frame) break;
            out.uplink.push_back(pcm16_to_le_bytes(uplink_pending_.data(), up_frame));
            ++uplink_frames_out_;
            uplink_pending_.erase(uplink_pending_.begin(), uplink_pending_.begin() + up_frame);
        }
    }

    // 3) AI 下行注入：全部交给引擎的注入队列（引擎负责 20ms 节奏与打断清空）
    if (!playback_pending_.empty()) {
        out.playback.swap(playback_pending_);
    }
    return out;
}

}  // namespace calldesk::media
