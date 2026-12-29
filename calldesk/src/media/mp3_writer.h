// SPDX-License-Identifier: GPL-3.0-or-later
// MP3（LAME）流式写入：实时编码 16-bit PCM → MP3 帧并落盘；结束 flush 尾部（PRD 7.2.3 扩展）
#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>

// 与 lame.h 中 `typedef struct lame_global_struct lame_global_flags;` 保持一致的前向声明
struct lame_global_struct;

namespace calldesk::media {

struct Mp3Info {
    int sample_rate = 16000;   // 输入 PCM 采样率（LAME 支持 8/11.025/12/16/22.05/24/32/44.1/48 kHz）
    int channels = 2;          // 1=单声道，2=双声道
    int bitrate_kbps = 64;     // 目标码率
};

class Mp3Writer {
public:
    Mp3Writer();
    ~Mp3Writer();
    Mp3Writer(const Mp3Writer&) = delete;
    Mp3Writer& operator=(const Mp3Writer&) = delete;

    // 打开编码器并创建文件
    bool open(const std::string& path, const Mp3Info& info, std::string* error = nullptr);
    // 追加交错的 16-bit PCM 帧（frame_count 个采样帧）
    bool append_pcm16(const int16_t* interleaved, size_t frame_count, std::string* error = nullptr);
    // 追加静音帧（暂停/保持时保持时间轴连续）
    bool append_silence(size_t frame_count, std::string* error = nullptr);
    // flush 编码器尾部并关闭文件
    bool finalize(std::string* error = nullptr);
    // 直接关闭（不 flush），丢弃编码器缓冲
    void abort();

    bool is_open() const { return file_.is_open(); }
    const Mp3Info& info() const { return info_; }
    uint64_t data_bytes() const { return data_bytes_; }
    size_t frames_written() const { return frames_written_; }

private:
    bool encode(const int16_t* pcm, size_t frame_count, std::string* error);
    bool write_out(const unsigned char* buf, int len, std::string* error);

    std::ofstream file_;
    std::string path_;
    Mp3Info info_{};
    lame_global_struct* lame_ = nullptr;
    uint64_t data_bytes_ = 0;
    size_t frames_written_ = 0;
    bool finalized_ = false;
    // 编码输出缓冲
    static constexpr size_t kOutBufSize = 8192;
    unsigned char out_buf_[kOutBufSize];
};

}  // namespace calldesk::media
