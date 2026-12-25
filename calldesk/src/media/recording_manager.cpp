// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/recording_manager.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "core/time_util.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif

namespace fs = std::filesystem;

namespace calldesk::media {

namespace {

std::string two_digits(int v) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d", v);
    return buf;
}

}  // namespace

void interleave_stereo(const int16_t* left, const int16_t* right, size_t frames, int channels,
                       std::vector<int16_t>& out) {
    out.clear();
    if (frames == 0) return;
    if (channels == 1) {
        out.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            const int32_t l = left ? left[i] : 0;
            const int32_t r = right ? right[i] : 0;
            out[i] = static_cast<int16_t>((l + r) / 2);
        }
        return;
    }
    out.resize(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        out[i * 2] = left ? left[i] : 0;
        out[i * 2 + 1] = right ? right[i] : 0;
    }
}

int seconds_for_bytes(uint64_t data_bytes, int sample_rate, int channels) {
    if (sample_rate <= 0 || channels <= 0) return 0;
    const uint64_t bytes_per_sec = static_cast<uint64_t>(sample_rate) * channels * 2;
    return static_cast<int>((data_bytes + bytes_per_sec / 2) / bytes_per_sec);
}

RecordingManager::RecordingManager(const RecordingConfig& cfg) : cfg_(cfg) {}

uint64_t RecordingManager::free_bytes() const {
#if defined(_WIN32)
    ULARGE_INTEGER avail;
    if (GetDiskFreeSpaceExA(fs::path(cfg_.dir).root_name().string().c_str(), &avail, nullptr, nullptr)) {
        return avail.QuadPart;
    }
    return UINT64_MAX;
#else
    struct statvfs st;
    if (statvfs(cfg_.dir.c_str(), &st) != 0) return UINT64_MAX;
    return static_cast<uint64_t>(st.f_bavail) * static_cast<uint64_t>(st.f_frsize);
#endif
}

bool RecordingManager::has_disk_space() const {
    return free_bytes() >= cfg_.min_free_bytes;
}

std::string RecordingManager::next_recording_id(int64_t now_ms) {
    const std::string date = date_compact(now_ms, true);
    auto it = daily_seq_.find(date);
    int best = it == daily_seq_.end() ? 0 : it->second;
    // 目录中已存在的同日文件（含不同月份目录），取最大序号
    std::error_code ec;
    const fs::path root(cfg_.dir);
    if (fs::exists(root, ec)) {
        for (auto mit = fs::recursive_directory_iterator(root, ec);
             !ec && mit != fs::recursive_directory_iterator(); mit.increment(ec)) {
            if (!mit->is_regular_file(ec)) continue;
            const std::string name = mit->path().filename().string();
            const std::string prefix = "rec-" + date + "-";
            // 形如 rec-YYYYMMDD-HHMM-NN.wav / .wav.part
            if (name.size() >= prefix.size() + 8 && name.compare(0, prefix.size(), prefix) == 0 &&
                name[prefix.size() + 4] == '-') {
                if (name.compare(name.size() - 4, 4, ".wav") == 0 ||
                    name.compare(name.size() - 9, 9, ".wav.part") == 0) {
                    try {
                        const int seq = std::stoi(name.substr(prefix.size() + 5, 2));
                        if (seq > best) best = seq;
                    } catch (...) {
                    }
                }
            }
        }
    }
    const int next = best + 1;
    daily_seq_[date] = next;
    return "rec-" + date + "-" + hhmm(now_ms, true) + "-" + two_digits(next);
}

std::string RecordingManager::start(const std::string& call_id, const std::string& call_record_id,
                                    int64_t now_ms, std::string* error) {
    if (call_id.empty()) {
        if (error) *error = "缺少通话 ID";
        return std::string();
    }
    if (active_.count(call_id)) {
        if (error) *error = "该通话已在录音";
        return active_[call_id].first.recording_id;
    }
    if (cfg_.dir.empty()) {
        if (error) *error = "未配置录音目录";
        return std::string();
    }
    std::error_code ec;
    fs::create_directories(cfg_.dir, ec);
    if (ec) {
        if (error) *error = "无法创建录音目录";
        return std::string();
    }
    if (!has_disk_space()) {
        if (error) *error = "磁盘剩余空间不足 500 MB，已停止新录音";
        return std::string();
    }
    const CivilTime local = civil_from_ms_local(now_ms);
    const fs::path subdir = fs::path(cfg_.dir) / two_digits(local.year % 100).insert(0, "20") /
                            two_digits(local.month);
    const std::string id = next_recording_id(now_ms);
    const std::string file_name = id + ".wav";
    fs::create_directories(subdir, ec);
    if (ec) {
        if (error) *error = "无法创建录音目录";
        return std::string();
    }
    const fs::path final_path = subdir / file_name;
    const fs::path part_path = subdir / (file_name + ".part");

    WavInfo info;
    info.sample_rate = cfg_.sample_rate;
    info.channels = cfg_.channels;
    auto writer = std::make_unique<WavWriter>();
    if (!writer->open(part_path.string(), info, error)) return std::string();

    ActiveRecording ar;
    ar.call_id = call_id;
    ar.call_record_id = call_record_id;
    ar.recording_id = id;
    ar.file_name = file_name;
    ar.final_path = final_path.string();
    ar.part_path = part_path.string();
    ar.started_at_ms = now_ms;
    active_[call_id] = {std::move(ar), std::move(writer)};
    return id;
}

bool RecordingManager::append(const std::string& call_id, const int16_t* left, const int16_t* right,
                              size_t frames, std::string* error) {
    auto it = active_.find(call_id);
    if (it == active_.end()) {
        if (error) *error = "该通话未在录音";
        return false;
    }
    ActiveRecording& ar = it->second.first;
    WavWriter& w = *it->second.second;
    bool ok = true;
    if (ar.paused) {
        ok = w.append_silence(frames, error);
    } else {
        static std::vector<int16_t> buf;
        interleave_stereo(left, right, frames, cfg_.channels, buf);
        ok = w.append_pcm16(buf.data(), frames, error);
    }
    if (ok) ar.frames += frames;
    return ok;
}

bool RecordingManager::set_paused(const std::string& call_id, bool paused) {
    auto it = active_.find(call_id);
    if (it == active_.end()) return false;
    it->second.first.paused = paused;
    return true;
}

bool RecordingManager::is_paused(const std::string& call_id) const {
    auto it = active_.find(call_id);
    return it != active_.end() && it->second.first.paused;
}

bool RecordingManager::stop(const std::string& call_id, int64_t /*now_ms*/, FinishedRecording* out,
                            std::string* error) {
    auto it = active_.find(call_id);
    if (it == active_.end()) {
        if (error) *error = "该通话未在录音";
        return false;
    }
    ActiveRecording ar = it->second.first;
    WavWriter& w = *it->second.second;
    const uint64_t data_bytes = w.data_bytes();
    if (!w.finalize(error)) {
        return false;
    }
    std::error_code ec;
    fs::rename(ar.part_path, ar.final_path, ec);
    if (ec) {
        if (error) *error = "录音文件重命名失败";
        return false;
    }
    if (out) {
        out->recording_id = ar.recording_id;
        out->file_name = ar.file_name;
        out->file_path = ar.final_path;
        out->call_id = ar.call_id;
        out->call_record_id = ar.call_record_id;
        out->data_bytes = data_bytes;
        out->size_bytes = data_bytes + 44;
        out->duration_sec = seconds_for_bytes(data_bytes, cfg_.sample_rate, cfg_.channels);
        out->sample_rate = cfg_.sample_rate;
        out->channels = cfg_.channels;
    }
    active_.erase(it);
    return true;
}

void RecordingManager::abort(const std::string& call_id) {
    auto it = active_.find(call_id);
    if (it == active_.end()) return;
    it->second.second->abort();
    active_.erase(it);
}

bool RecordingManager::is_recording(const std::string& call_id) const {
    return active_.count(call_id) > 0;
}

const ActiveRecording* RecordingManager::active(const std::string& call_id) const {
    auto it = active_.find(call_id);
    return it == active_.end() ? nullptr : &it->second.first;
}

std::vector<RecoveredRecording> RecordingManager::recover_partials(std::string* error) {
    std::vector<RecoveredRecording> out;
    std::error_code ec;
    const fs::path root(cfg_.dir);
    if (!fs::exists(root, ec)) return out;
    std::vector<fs::path> parts;
    for (auto mit = fs::recursive_directory_iterator(root, ec);
         !ec && mit != fs::recursive_directory_iterator(); mit.increment(ec)) {
        if (!mit->is_regular_file(ec)) continue;
        if (mit->path().extension() == ".part") parts.push_back(mit->path());
    }
    std::sort(parts.begin(), parts.end());
    for (const fs::path& part : parts) {
        uint64_t data = 0;
        if (!WavWriter::repair_header(part.string(), &data, error)) {
            if (error) *error += "（" + part.filename().string() + "）";
            continue;
        }
        fs::path final = part;
        final.replace_extension("");  // rec-xxx.wav.part → rec-xxx.wav
        fs::rename(part, final, ec);
        if (ec) continue;
        RecoveredRecording r;
        r.file_name = final.filename().string();
        r.recording_id = final.stem().string();
        r.file_path = final.string();
        r.size_bytes = data + 44;
        r.duration_sec = seconds_for_bytes(data, cfg_.sample_rate, cfg_.channels);
        out.push_back(r);
    }
    return out;
}

uint64_t RecordingManager::dir_size_bytes() const {
    std::error_code ec;
    uint64_t total = 0;
    const fs::path root(cfg_.dir);
    if (!fs::exists(root, ec)) return 0;
    for (auto mit = fs::recursive_directory_iterator(root, ec);
         !ec && mit != fs::recursive_directory_iterator(); mit.increment(ec)) {
        if (mit->is_regular_file(ec)) {
            const auto sz = mit->file_size(ec);
            if (!ec) total += static_cast<uint64_t>(sz);
        }
    }
    return total;
}

int RecordingManager::count_in_month(int64_t now_ms) const {
    std::error_code ec;
    int count = 0;
    const fs::path root(cfg_.dir);
    if (!fs::exists(root, ec)) return 0;
    for (auto mit = fs::recursive_directory_iterator(root, ec);
         !ec && mit != fs::recursive_directory_iterator(); mit.increment(ec)) {
        if (!mit->is_regular_file(ec)) continue;
        const std::string name = mit->path().filename().string();
        if (name.size() < 18 || name.compare(0, 4, "rec-") != 0) continue;
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".wav") != 0) continue;
        const std::string ym = date_compact(now_ms, true).substr(0, 6);
        if (name.compare(4, 6, ym) == 0) ++count;
    }
    return count;
}

}  // namespace calldesk::media
