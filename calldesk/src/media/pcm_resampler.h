// SPDX-License-Identifier: GPL-3.0-or-later
// PCM16 线性重采样与字节/采样互转（PRD 7.3.10 / 7.2.3）：
// AI 上行（客户 RTP → sample_rate_to_server）与下行（TTS → 通话采样率）共用。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace calldesk::media {

// PCM16LE 字节流 → int16 采样；channels>1 时各声道取平均混为单声道（<=0 按 1 处理）。
std::vector<int16_t> pcm16_from_le_bytes(const uint8_t* data, size_t bytes, int channels);
// int16 采样 → PCM16LE 字节流
std::vector<uint8_t> pcm16_to_le_bytes(const int16_t* pcm, size_t samples);
// int16 饱和相加
int16_t sat_add_i16(int16_t a, int16_t b);

// 流式线性插值重采样器：跨块保持相位，连续输入不会引入漂移。
class PcmResampler {
public:
    PcmResampler(int in_rate, int out_rate);

    int in_rate() const { return in_rate_; }
    int out_rate() const { return out_rate_; }
    bool passthrough() const { return in_rate_ == out_rate_; }

    void reset();
    void set_rates(int in_rate, int out_rate);

    // 输入 n 个 int16 采样，将本次可产出的采样追加到 out。
    void process(const int16_t* in, size_t n, std::vector<int16_t>& out);

private:
    int in_rate_ = 16000;
    int out_rate_ = 16000;
    double step_ = 1.0;       // 每个输出采样对应的输入采样数（in/out）
    double next_pos_ = 0.0;   // 下一个输出采样在全局输入索引中的浮点位置
    int64_t base_ = 0;        // buf_ 首元素对应的全局输入索引
    std::vector<int16_t> buf_;
};

}  // namespace calldesk::media
