// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/mp3_writer.h"

#include <cstring>
#include <vector>

#if defined(CALLDESK_HAVE_MP3)
#include <lame/lame.h>

namespace calldesk::media {

namespace {

// 将 LAME 错误码映射为可读信息（lame 没有官方错误字符串接口，这里按常用码解释）
std::string lame_error_msg(int code) {
    switch (code) {
        case -1:
            return "MP3 缓冲区太小";
        case -2:
            return "malloc 失败";
        case -3:
            return "lame_init_params 未调用";
        case -4:
            return "音频参数非法";
        case 0:
            return "编码失败";
        default:
            return "LAME 错误码 " + std::to_string(code);
    }
}

}  // namespace

Mp3Writer::Mp3Writer() = default;

Mp3Writer::~Mp3Writer() {
    if (lame_) {
        lame_close(lame_);
        lame_ = nullptr;
    }
}

bool Mp3Writer::open(const std::string& path, const Mp3Info& info, std::string* error) {
    if (file_.is_open()) file_.close();
    path_ = path;
    info_ = info;
    data_bytes_ = 0;
    frames_written_ = 0;
    finalized_ = false;

    if (info_.channels < 1 || info_.channels > 2 || info_.sample_rate < 8000 ||
        info_.sample_rate > 48000) {
        if (error) *error = "MP3 参数不受支持";
        return false;
    }

    file_.open(path, std::ios::binary | std::ios::trunc);
    if (!file_.is_open()) {
        if (error) *error = "无法创建录音文件";
        return false;
    }

    lame_ = lame_init();
    if (!lame_) {
        file_.close();
        if (error) *error = "LAME 编码器初始化失败";
        return false;
    }
    lame_set_in_samplerate(lame_, info_.sample_rate);
    lame_set_num_channels(lame_, info_.channels);
    lame_set_brate(lame_, info_.bitrate_kbps);
    lame_set_quality(lame_, 5);  // 5=中等质量（速度与音质折中）
    // 输出纯 MP3 帧（不含 ID3 标签），便于流式拼接
    lame_set_write_id3tag_automatic(lame_, 0);
    lame_set_bWriteVbrTag(lame_, 0);
    if (lame_init_params(lame_) < 0) {
        lame_close(lame_);
        lame_ = nullptr;
        file_.close();
        if (error) *error = "LAME 参数初始化失败";
        return false;
    }
    return true;
}

bool Mp3Writer::write_out(const unsigned char* buf, int len, std::string* error) {
    if (len <= 0) return true;
    file_.write(reinterpret_cast<const char*>(buf), len);
    if (!file_.good()) {
        if (error) *error = "录音写入失败";
        return false;
    }
    data_bytes_ += static_cast<uint64_t>(len);
    return true;
}

bool Mp3Writer::encode(const int16_t* pcm, size_t frame_count, std::string* error) {
    if (!lame_ || !file_.is_open() || finalized_) {
        if (error) *error = "录音文件未打开";
        return false;
    }
    if (frame_count == 0) return true;

    const int n_channels = info_.channels;
    const size_t total_samples = frame_count * static_cast<size_t>(n_channels);
    size_t offset = 0;
    while (offset < total_samples) {
        const size_t chunk_samples = std::min(total_samples - offset, size_t(576 * n_channels));
        // LAME 期望的输入缓冲类型：单声道 short*，双声道 short[2][N]
        int written = 0;
        if (n_channels == 1) {
            const short* in = reinterpret_cast<const short*>(pcm + offset);
            written = lame_encode_buffer(lame_, in, nullptr, static_cast<int>(chunk_samples),
                                         out_buf_, static_cast<int>(kOutBufSize));
        } else {
            // 将交错的 L/R 拆分为 lame 需要的两路平面缓冲
            const size_t frames_in_chunk = chunk_samples / 2;
            static thread_local std::vector<short> lbuf;
            static thread_local std::vector<short> rbuf;
            lbuf.resize(frames_in_chunk);
            rbuf.resize(frames_in_chunk);
            for (size_t i = 0; i < frames_in_chunk; ++i) {
                lbuf[i] = static_cast<short>(pcm[offset + i * 2]);
                rbuf[i] = static_cast<short>(pcm[offset + i * 2 + 1]);
            }
            written = lame_encode_buffer(lame_, lbuf.data(), rbuf.data(),
                                         static_cast<int>(frames_in_chunk), out_buf_,
                                         static_cast<int>(kOutBufSize));
        }
        if (written < 0) {
            if (error) *error = lame_error_msg(written);
            return false;
        }
        if (!write_out(out_buf_, written, error)) return false;
        offset += chunk_samples;
    }
    frames_written_ += frame_count;
    return true;
}

bool Mp3Writer::append_pcm16(const int16_t* interleaved, size_t frame_count, std::string* error) {
    if (frame_count == 0) return true;
    if (!interleaved) {
        if (error) *error = "音频数据为空";
        return false;
    }
    return encode(interleaved, frame_count, error);
}

bool Mp3Writer::append_silence(size_t frame_count, std::string* error) {
    if (frame_count == 0) return true;
    static thread_local std::vector<int16_t> zeros;
    const size_t samples = frame_count * static_cast<size_t>(info_.channels);
    zeros.assign(samples, 0);
    return encode(zeros.data(), frame_count, error);
}

bool Mp3Writer::finalize(std::string* error) {
    if (!lame_ || !file_.is_open()) {
        if (error) *error = "录音文件未打开";
        return false;
    }
    // flush 编码器尾部缓冲
    const int flushed = lame_encode_flush(lame_, out_buf_, static_cast<int>(kOutBufSize));
    if (flushed < 0) {
        if (error) *error = lame_error_msg(flushed);
    } else if (!write_out(out_buf_, flushed, error)) {
        return false;
    }
    file_.flush();
    const bool good = file_.good();
    file_.close();
    lame_close(lame_);
    lame_ = nullptr;
    finalized_ = true;
    if (!good) {
        if (error) *error = "录音写入失败";
        return false;
    }
    return true;
}

void Mp3Writer::abort() {
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
    if (lame_) {
        lame_close(lame_);
        lame_ = nullptr;
    }
    finalized_ = true;
}

}  // namespace calldesk::media

#else  // !CALLDESK_HAVE_MP3 —— 无 LAME 时提供 stub，MP3 选项回退 WAV

namespace calldesk::media {

Mp3Writer::Mp3Writer() = default;
Mp3Writer::~Mp3Writer() = default;

bool Mp3Writer::open(const std::string&, const Mp3Info&, std::string* error) {
    if (error) *error = "未启用 MP3 编码（缺少 libmp3lame）";
    return false;
}
bool Mp3Writer::append_pcm16(const int16_t*, size_t, std::string* error) {
    if (error) *error = "未启用 MP3 编码";
    return false;
}
bool Mp3Writer::append_silence(size_t, std::string* error) {
    if (error) *error = "未启用 MP3 编码";
    return false;
}
bool Mp3Writer::finalize(std::string* error) {
    if (error) *error = "未启用 MP3 编码";
    return false;
}
void Mp3Writer::abort() { finalized_ = true; }

}  // namespace calldesk::media

#endif  // CALLDESK_HAVE_MP3
