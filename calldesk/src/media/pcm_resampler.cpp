// SPDX-License-Identifier: GPL-3.0-or-later
// PCM16 线性重采样与字节/采样互转（PRD 7.3.10 / 7.2.3）。
#include "media/pcm_resampler.h"

#include <algorithm>
#include <cmath>

namespace calldesk::media {

std::vector<int16_t> pcm16_from_le_bytes(const uint8_t* data, size_t bytes, int channels) {
    if (!data || bytes < 2) return {};
    if (channels <= 0) channels = 1;
    const size_t total_samples = bytes / 2;
    const size_t frames = total_samples / static_cast<size_t>(channels);
    std::vector<int16_t> out;
    out.reserve(frames);
    for (size_t f = 0; f < frames; ++f) {
        int32_t acc = 0;
        for (int c = 0; c < channels; ++c) {
            const uint8_t* p = data + (f * static_cast<size_t>(channels) + static_cast<size_t>(c)) * 2;
            const int16_t s = static_cast<int16_t>(static_cast<uint16_t>(p[0]) |
                                                   (static_cast<uint16_t>(p[1]) << 8));
            acc += s;
        }
        out.push_back(static_cast<int16_t>(acc / channels));
    }
    return out;
}

std::vector<uint8_t> pcm16_to_le_bytes(const int16_t* pcm, size_t samples) {
    std::vector<uint8_t> out;
    if (!pcm || samples == 0) return out;
    out.resize(samples * 2);
    for (size_t i = 0; i < samples; ++i) {
        const uint16_t v = static_cast<uint16_t>(pcm[i]);
        out[i * 2] = static_cast<uint8_t>(v & 0xFF);
        out[i * 2 + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    }
    return out;
}

int16_t sat_add_i16(int16_t a, int16_t b) {
    const int32_t s = static_cast<int32_t>(a) + static_cast<int32_t>(b);
    if (s > 32767) return 32767;
    if (s < -32768) return -32768;
    return static_cast<int16_t>(s);
}

PcmResampler::PcmResampler(int in_rate, int out_rate) { set_rates(in_rate, out_rate); }

void PcmResampler::set_rates(int in_rate, int out_rate) {
    in_rate_ = in_rate > 0 ? in_rate : 16000;
    out_rate_ = out_rate > 0 ? out_rate : in_rate_;
    step_ = static_cast<double>(in_rate_) / static_cast<double>(out_rate_);
    reset();
}

void PcmResampler::reset() {
    next_pos_ = static_cast<double>(base_);
    buf_.clear();
}

void PcmResampler::process(const int16_t* in, size_t n, std::vector<int16_t>& out) {
    if (!in || n == 0) return;
    if (passthrough()) {
        out.insert(out.end(), in, in + n);
        return;
    }
    buf_.insert(buf_.end(), in, in + n);
    for (;;) {
        double rel = next_pos_ - static_cast<double>(base_);
        if (rel < 0.0) {
            next_pos_ = static_cast<double>(base_);
            rel = 0.0;
        }
        const size_t i = static_cast<size_t>(rel);
        const double frac = rel - static_cast<double>(i);
        if (frac <= 1e-12) {
            if (i >= buf_.size()) break;
            out.push_back(buf_[i]);
        } else {
            if (i + 1 >= buf_.size()) break;
            const double delta = static_cast<double>(buf_[i + 1]) - static_cast<double>(buf_[i]);
            const int32_t v = static_cast<int32_t>(buf_[i]) +
                              static_cast<int32_t>(std::lround(delta * frac));
            out.push_back(static_cast<int16_t>(std::clamp<int32_t>(v, -32768, 32767)));
        }
        next_pos_ += step_;
    }
    // 丢弃 next_pos_ 之前的输入，仅保留插值需要的当前采样（floor(next_pos_)）
    const int64_t keep_from = static_cast<int64_t>(std::floor(next_pos_)) - base_;
    if (keep_from > 0) {
        if (static_cast<size_t>(keep_from) >= buf_.size()) {
            base_ += static_cast<int64_t>(buf_.size());
            buf_.clear();
        } else {
            buf_.erase(buf_.begin(), buf_.begin() + keep_from);
            base_ += keep_from;
        }
    }
}

}  // namespace calldesk::media
