// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/wav_writer.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace calldesk::media {

namespace {

void put_u16(std::string& s, uint16_t v) {
    s.push_back(static_cast<char>(v & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
}
void put_u32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>(v & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>((v >> 16) & 0xFF));
    s.push_back(static_cast<char>((v >> 24) & 0xFF));
}
uint16_t get_u16(const unsigned char* p) {
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
uint32_t get_u32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

constexpr size_t kHeaderSize = 44;

uint32_t frame_bytes(const WavInfo& i) {
    return static_cast<uint32_t>(i.channels * (i.bits_per_sample / 8));
}

}  // namespace

WavWriter::~WavWriter() {
    if (file_.is_open()) {
        // 未 finalize 就析构：尽量回写头，避免留下无长度的文件
        finalize(nullptr);
    }
}

bool WavWriter::open(const std::string& path, const WavInfo& info, std::string* error) {
    if (file_.is_open()) file_.close();
    path_ = path;
    info_ = info;
    data_bytes_ = 0;
    finalized_ = false;
    if (info_.channels < 1 || info_.channels > 2 || info_.sample_rate < 8000 ||
        info_.sample_rate > 48000 || info_.bits_per_sample != 16) {
        if (error) *error = "WAV 参数不受支持";
        return false;
    }
    file_.open(path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!file_.is_open()) {
        if (error) *error = "无法创建录音文件";
        return false;
    }
    if (!write_header(0, 0)) {
        if (error) *error = "无法写入 WAV 头";
        file_.close();
        return false;
    }
    file_.seekp(static_cast<std::streamoff>(kHeaderSize));
    return true;
}

bool WavWriter::write_header(uint32_t riff_size, uint32_t data_size) {
    std::string h;
    h.reserve(kHeaderSize);
    h.append("RIFF");
    put_u32(h, riff_size);
    h.append("WAVE");
    h.append("fmt ");
    put_u32(h, 16);
    put_u16(h, 1);  // PCM
    put_u16(h, static_cast<uint16_t>(info_.channels));
    put_u32(h, static_cast<uint32_t>(info_.sample_rate));
    put_u32(h, static_cast<uint32_t>(info_.sample_rate) * frame_bytes(info_));
    put_u16(h, static_cast<uint16_t>(frame_bytes(info_)));
    put_u16(h, static_cast<uint16_t>(info_.bits_per_sample));
    h.append("data");
    put_u32(h, data_size);
    file_.clear();
    file_.seekp(0);
    file_.write(h.data(), static_cast<std::streamsize>(h.size()));
    file_.flush();
    return file_.good();
}

bool WavWriter::flush_and_seek(uint64_t offset) {
    file_.clear();
    file_.seekp(static_cast<std::streamoff>(offset));
    return file_.good();
}

bool WavWriter::append_pcm16(const int16_t* interleaved, size_t frame_count, std::string* error) {
    if (!file_.is_open() || finalized_) {
        if (error) *error = "录音文件未打开";
        return false;
    }
    if (frame_count == 0) return true;
    if (!interleaved) {
        if (error) *error = "音频数据为空";
        return false;
    }
    const size_t bytes = frame_count * frame_bytes(info_);
    file_.write(reinterpret_cast<const char*>(interleaved), static_cast<std::streamsize>(bytes));
    if (!file_.good()) {
        if (error) *error = "录音写入失败";
        return false;
    }
    data_bytes_ += bytes;
    return true;
}

bool WavWriter::append_silence(size_t frame_count, std::string* error) {
    if (!file_.is_open() || finalized_) {
        if (error) *error = "录音文件未打开";
        return false;
    }
    static const std::vector<char> kZero(64 * 1024, 0);
    size_t remaining = frame_count * frame_bytes(info_);
    while (remaining > 0) {
        const size_t n = std::min(remaining, kZero.size());
        file_.write(kZero.data(), static_cast<std::streamsize>(n));
        if (!file_.good()) {
            if (error) *error = "录音写入失败";
            return false;
        }
        remaining -= n;
        data_bytes_ += n;
    }
    return true;
}

bool WavWriter::finalize(std::string* error) {
    if (!file_.is_open()) {
        if (error) *error = "录音文件未打开";
        return false;
    }
    const uint32_t data = static_cast<uint32_t>(std::min<uint64_t>(data_bytes_, 0xFFFFFF00ULL));
    const bool ok = write_header(36 + data, data);
    file_.flush();
    const bool good = file_.good();
    file_.close();
    finalized_ = true;
    if (!ok || !good) {
        if (error) *error = "无法回写 WAV 头";
        return false;
    }
    return true;
}

void WavWriter::abort() {
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
    finalized_ = true;
}

size_t WavWriter::frames_written() const {
    const uint32_t fb = frame_bytes(info_);
    return fb == 0 ? 0 : static_cast<size_t>(data_bytes_ / fb);
}

bool WavWriter::read_header(const std::string& path, WavInfo* info, uint64_t* data_bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    unsigned char h[kHeaderSize];
    in.read(reinterpret_cast<char*>(h), kHeaderSize);
    if (in.gcount() != static_cast<std::streamsize>(kHeaderSize)) return false;
    if (std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVE", 4) != 0) return false;
    if (std::memcmp(h + 12, "fmt ", 4) != 0) return false;
    const uint32_t fmt_size = get_u32(h + 16);
    if (fmt_size != 16) return false;
    const uint16_t format = get_u16(h + 20);
    if (format != 1) return false;
    WavInfo i;
    i.channels = get_u16(h + 22);
    i.sample_rate = static_cast<int>(get_u32(h + 24));
    i.bits_per_sample = get_u16(h + 34);
    if (std::memcmp(h + 36, "data", 4) != 0) return false;
    if (i.channels < 1 || i.channels > 2 || i.bits_per_sample != 16) return false;
    uint32_t declared = get_u32(h + 40);
    in.seekg(0, std::ios::end);
    const std::streamoff total = in.tellg();
    if (total < static_cast<std::streamoff>(kHeaderSize)) return false;
    uint64_t actual = static_cast<uint64_t>(total) - kHeaderSize;
    const uint32_t fb = frame_bytes(i);
    actual -= actual % fb;
    if (declared != 0 && declared < actual) actual = declared;  // 以头声明为上限
    if (info) *info = i;
    if (data_bytes) *data_bytes = actual;
    return true;
}

bool WavWriter::repair_header(const std::string& path, uint64_t* data_bytes, std::string* error) {
    WavInfo i;
    if (!read_header(path, &i, nullptr)) {
        if (error) *error = "不是有效的 WAV 文件";
        return false;
    }
    std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!f.is_open()) {
        if (error) *error = "无法打开录音文件";
        return false;
    }
    f.seekg(0, std::ios::end);
    const std::streamoff total = f.tellg();
    uint64_t actual = static_cast<uint64_t>(total) - kHeaderSize;
    const uint32_t fb = frame_bytes(i);
    actual -= actual % fb;
    // 截断到整帧边界
    if (actual + kHeaderSize < static_cast<uint64_t>(total)) {
        f.close();
        // 用 truncate 语义重写：读取有效数据后写回
        std::ifstream src(path, std::ios::binary);
        std::string buf(static_cast<size_t>(kHeaderSize + actual), '\0');
        src.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        src.close();
        std::ofstream dst(path, std::ios::binary | std::ios::trunc);
        dst.write(buf.data(), static_cast<std::streamsize>(buf.size()));
        dst.close();
        f.open(path, std::ios::binary | std::ios::in | std::ios::out);
        if (!f.is_open()) {
            if (error) *error = "无法重写录音文件";
            return false;
        }
    }
    // 写入正确的 RIFF/data 长度
    std::string h;
    h.reserve(kHeaderSize);
    h.append("RIFF");
    put_u32(h, static_cast<uint32_t>(36 + std::min<uint64_t>(actual, 0xFFFFFF00ULL)));
    h.append("WAVEfmt ");
    put_u32(h, 16);
    put_u16(h, 1);
    put_u16(h, static_cast<uint16_t>(i.channels));
    put_u32(h, static_cast<uint32_t>(i.sample_rate));
    put_u32(h, static_cast<uint32_t>(i.sample_rate) * frame_bytes(i));
    put_u16(h, static_cast<uint16_t>(frame_bytes(i)));
    put_u16(h, 16);
    h.append("data");
    put_u32(h, static_cast<uint32_t>(std::min<uint64_t>(actual, 0xFFFFFF00ULL)));
    f.seekp(0);
    f.write(h.data(), static_cast<std::streamsize>(h.size()));
    f.flush();
    if (!f.good()) {
        if (error) *error = "无法修复 WAV 头";
        return false;
    }
    if (data_bytes) *data_bytes = actual;
    return true;
}

}  // namespace calldesk::media
