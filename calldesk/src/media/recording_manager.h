// SPDX-License-Identifier: GPL-3.0-or-later
// 录音管线：命名 rec-YYYYMMDD-HHMM-NN.wav、按年/月目录、.part 原子重命名、暂停写静音、磁盘空间保护、
// 崩溃恢复扫描 .part 并修复 WAV 头（PRD 6.6 / 7.2.3）
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "media/mp3_writer.h"
#include "media/wav_writer.h"

namespace calldesk::media {

// 录音容器格式（持久化到 recordings.format；"wav" 或 "mp3"）
enum class RecordingFormat { kWav, kMp3 };

inline RecordingFormat parse_format(const std::string& s) {
    if (s == "mp3") return RecordingFormat::kMp3;
    return RecordingFormat::kWav;
}

inline const char* format_name(RecordingFormat f) {
    return f == RecordingFormat::kMp3 ? "mp3" : "wav";
}

inline const char* format_ext(RecordingFormat f) {
    return f == RecordingFormat::kMp3 ? ".mp3" : ".wav";
}

// 音频文件写入器抽象（WAV / MP3 共用），便于 RecordingManager 按格式切换
class IAudioFileWriter {
public:
    virtual ~IAudioFileWriter() = default;
    virtual bool open(const std::string& path, int sample_rate, int channels,
                      std::string* error) = 0;
    virtual bool append_pcm16(const int16_t* interleaved, size_t frame_count,
                              std::string* error) = 0;
    virtual bool append_silence(size_t frame_count, std::string* error) = 0;
    virtual bool finalize(std::string* error) = 0;
    virtual void abort() = 0;
    virtual uint64_t data_bytes() const = 0;
};

// WAV 写入器适配（委托 WavWriter）
class WavFileWriter final : public IAudioFileWriter {
public:
    bool open(const std::string& path, int sample_rate, int channels, std::string* error) override {
        WavInfo info;
        info.sample_rate = sample_rate;
        info.channels = channels;
        info.bits_per_sample = 16;
        return w_.open(path, info, error);
    }
    bool append_pcm16(const int16_t* interleaved, size_t frame_count,
                      std::string* error) override {
        return w_.append_pcm16(interleaved, frame_count, error);
    }
    bool append_silence(size_t frame_count, std::string* error) override {
        return w_.append_silence(frame_count, error);
    }
    bool finalize(std::string* error) override { return w_.finalize(error); }
    void abort() override { w_.abort(); }
    uint64_t data_bytes() const override { return w_.data_bytes(); }

private:
    WavWriter w_;
};

// MP3 写入器适配（委托 Mp3Writer）
class Mp3FileWriter final : public IAudioFileWriter {
public:
    explicit Mp3FileWriter(int bitrate_kbps = 64) : bitrate_kbps_(bitrate_kbps) {}
    bool open(const std::string& path, int sample_rate, int channels, std::string* error) override {
        Mp3Info info;
        info.sample_rate = sample_rate;
        info.channels = channels;
        info.bitrate_kbps = bitrate_kbps_;
        return m_.open(path, info, error);
    }
    bool append_pcm16(const int16_t* interleaved, size_t frame_count,
                      std::string* error) override {
        return m_.append_pcm16(interleaved, frame_count, error);
    }
    bool append_silence(size_t frame_count, std::string* error) override {
        return m_.append_silence(frame_count, error);
    }
    bool finalize(std::string* error) override { return m_.finalize(error); }
    void abort() override { m_.abort(); }
    uint64_t data_bytes() const override { return m_.data_bytes(); }

private:
    Mp3Writer m_;
    int bitrate_kbps_;
};

struct RecordingConfig {
    std::string dir;         // 默认 ~/CallDesk/recordings（已展开）
    int sample_rate = 16000; // 16 kHz
    int channels = 2;        // 左=坐席，右=客户
    RecordingFormat format = RecordingFormat::kWav;
    int mp3_bitrate_kbps = 64;
    uint64_t min_free_bytes = 500ULL * 1024 * 1024;  // 低于 500 MB 拒绝新录音
};

struct ActiveRecording {
    std::string call_id;
    std::string call_record_id;
    std::string recording_id;  // rec-YYYYMMDD-HHMM-NN
    std::string file_name;     // rec-YYYYMMDD-HHMM-NN.wav / .mp3
    std::string final_path;
    std::string part_path;
    RecordingFormat format = RecordingFormat::kWav;
    int64_t started_at_ms = 0;
    bool paused = false;
    uint64_t frames = 0;
};

struct FinishedRecording {
    std::string recording_id;
    std::string file_name;
    std::string file_path;
    std::string format = "wav";
    std::string call_id;
    std::string call_record_id;
    uint64_t size_bytes = 0;  // 文件总字节（含头/帧）
    uint64_t data_bytes = 0;
    int duration_sec = 0;
    int sample_rate = 16000;
    int channels = 2;
};

struct RecoveredRecording {
    std::string recording_id;
    std::string file_name;
    std::string file_path;
    uint64_t size_bytes = 0;
    int duration_sec = 0;
};

class RecordingManager {
public:
    explicit RecordingManager(const RecordingConfig& cfg);

    const RecordingConfig& config() const { return cfg_; }

    // 开始一段录音；失败返回空字符串并写 error（不中断通话，调用方记 REC_FAILED）
    std::string start(const std::string& call_id, const std::string& call_record_id,
                      int64_t now_ms, std::string* error = nullptr);
    // 追加一帧双声道 PCM：left=坐席（本地麦），right=客户（远端），frames 个采样点
    bool append(const std::string& call_id, const int16_t* left, const int16_t* right, size_t frames,
                std::string* error = nullptr);
    // 暂停/恢复：暂停期间调用 append 写入等长静音帧，保持时间轴连续（PRD 7.2.3）
    bool set_paused(const std::string& call_id, bool paused);
    bool is_paused(const std::string& call_id) const;
    // 结束：回写 WAV 头 → 原子重命名 .part → .wav
    bool stop(const std::string& call_id, int64_t now_ms, FinishedRecording* out,
              std::string* error = nullptr);
    // 异常中止：保留 .part（供下次启动恢复）
    void abort(const std::string& call_id);

    bool is_recording(const std::string& call_id) const;
    const ActiveRecording* active(const std::string& call_id) const;
    size_t active_count() const { return active_.size(); }

    // 启动时扫描目录下 *.part，修复 WAV 头并改名为 .wav
    std::vector<RecoveredRecording> recover_partials(std::string* error = nullptr);

    // 生成录音编号（按当日已有文件与活动会话取最大序号 +1，两位补零）
    std::string next_recording_id(int64_t now_ms);

    // 磁盘可用空间（字节）；无法获取时返回 UINT64_MAX
    uint64_t free_bytes() const;
    bool has_disk_space() const;

    // 目录占用（字节）与当月录音条数（.wav 文件，按文件名日期前缀统计）
    uint64_t dir_size_bytes() const;
    int count_in_month(int64_t now_ms) const;

private:
    RecordingConfig cfg_;
    std::map<std::string, std::pair<ActiveRecording, std::unique_ptr<IAudioFileWriter>>> active_;
    std::map<std::string, int> daily_seq_;  // date_compact → 已分配最大序号
};

// 组合左右声道到交错缓冲（channels=2: L,R,L,R…；channels=1: (L+R)/2）
void interleave_stereo(const int16_t* left, const int16_t* right, size_t frames, int channels,
                       std::vector<int16_t>& out);

// 由数据字节数计算秒数（四舍五入到最近秒）
int seconds_for_bytes(uint64_t data_bytes, int sample_rate, int channels);

}  // namespace calldesk::media
