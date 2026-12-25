// SPDX-License-Identifier: GPL-3.0-or-later
// WAV（16-bit PCM）流式写入：先写 44 字节头占位，结束时回写长度；支持崩溃后按文件长度修复头（PRD 7.2.3）
#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>

namespace calldesk::media {

struct WavInfo {
    int sample_rate = 16000;
    int channels = 2;
    int bits_per_sample = 16;
};

class WavWriter {
public:
    WavWriter() = default;
    ~WavWriter();
    WavWriter(const WavWriter&) = delete;
    WavWriter& operator=(const WavWriter&) = delete;

    // 打开并写入占位头（RIFF/data 长度先写 0，结束时回写）
    bool open(const std::string& path, const WavInfo& info, std::string* error = nullptr);
    // 追加交错的 16-bit PCM 帧（frame_count 个采样帧）
    bool append_pcm16(const int16_t* interleaved, size_t frame_count, std::string* error = nullptr);
    // 追加静音帧（暂停/保持时保持时间轴连续）
    bool append_silence(size_t frame_count, std::string* error = nullptr);
    // 回写 RIFF/data 长度并关闭
    bool finalize(std::string* error = nullptr);
    // 直接关闭（不回写头），保留已写入字节供 repair_header 修复
    void abort();

    bool is_open() const { return file_.is_open(); }
    const WavInfo& info() const { return info_; }
    uint64_t data_bytes() const { return data_bytes_; }
    size_t frames_written() const;

    // 崩溃恢复：按文件实际长度重写 RIFF/data 长度（截断到整帧边界），返回修复后的数据字节数
    static bool repair_header(const std::string& path, uint64_t* data_bytes = nullptr,
                              std::string* error = nullptr);
    // 读取文件头；data_bytes 输出实际可读的数据字节数（不超过头声明值）
    static bool read_header(const std::string& path, WavInfo* info, uint64_t* data_bytes = nullptr);

private:
    bool write_header(uint32_t riff_size, uint32_t data_size);
    bool flush_and_seek(uint64_t offset);

    std::fstream file_;
    std::string path_;
    WavInfo info_{};
    uint64_t data_bytes_ = 0;
    bool finalized_ = false;
};

}  // namespace calldesk::media
