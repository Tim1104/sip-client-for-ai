// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater/fs_update_platform.h"

#include <filesystem>
#include <fstream>

#include "core/json.h"

namespace calldesk::updater {

namespace fs = std::filesystem;

namespace {

// 把目录路径编码为「发布身份」JSON（candidate/previous 语义），可从身份还原路径
std::string encode_release(const std::string& version, const std::string& path) {
    Json j = Json::object();
    j["version"] = Json(version);
    j["identity"] = Json(path);
    return j.dump();
}

bool decode_release(const std::string& release, std::string* version, std::string* path) {
    Json j;
    if (!Json::parse(release, j) || !j.is_object()) return false;
    const Json* v = j.find("version");
    const Json* p = j.find("identity");
    if (!v || !p || !v->is_string() || !p->is_string()) return false;
    if (version) *version = v->as_string();
    if (path) *path = p->as_string();
    return true;
}

}  // namespace

FilesystemUpdatePlatform::FilesystemUpdatePlatform(std::string install_root,
                                                   RestartFn restart_cmd)
    : install_root_(std::move(install_root)), restart_cmd_(std::move(restart_cmd)) {
    // 规范化（去尾斜杠）
    while (install_root_.size() > 1 && (install_root_.back() == '/' || install_root_.back() == '\\'))
        install_root_.pop_back();
    staging_dir_ = install_root_ + ".update-staging";
    backup_dir_ = install_root_ + ".backup";
    // 当前运行版本：从安装目录的版本标记读取，读不到回退 "0.0.0"
    if (!read_version(install_root_, &running_version_)) running_version_ = "0.0.0";
}

std::string FilesystemUpdatePlatform::current_release() {
    return encode_release(running_version_, install_root_);
}

bool FilesystemUpdatePlatform::copy_tree(const std::string& from, const std::string& to,
                                         std::string* fail_reason) {
    std::error_code ec;
    fs::path src(from), dst(to);
    if (!fs::exists(src, ec)) {
        if (fail_reason) *fail_reason = "source_missing";
        return false;
    }
    fs::remove_all(dst, ec);
    ec.clear();
    fs::create_directories(dst.parent_path(), ec);
    ec.clear();
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (fail_reason) *fail_reason = "copy_failed:" + ec.message();
        return false;
    }
    return true;
}

bool FilesystemUpdatePlatform::remove_tree(const std::string& dir, std::string* fail_reason) {
    std::error_code ec;
    fs::remove_all(dir, ec);
    if (ec) {
        if (fail_reason) *fail_reason = "remove_failed:" + ec.message();
        return false;
    }
    return true;
}

bool FilesystemUpdatePlatform::write_version_marker(const std::string& dir, const std::string& version,
                                                    std::string* fail_reason) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream ofs((fs::path(dir) / version_marker_).string(), std::ios::trunc);
    if (!ofs) {
        if (fail_reason) *fail_reason = "marker_write_failed";
        return false;
    }
    ofs << version << "\n";
    ofs.flush();
    return ofs.good();
}

bool FilesystemUpdatePlatform::read_version(const std::string& dir, std::string* out) {
    std::ifstream ifs((fs::path(dir) / version_marker_).string());
    if (!ifs) return false;
    std::string v;
    std::getline(ifs, v);
    if (v.empty()) return false;
    if (out) *out = v;
    return true;
}

bool FilesystemUpdatePlatform::swap_dir(const std::string& from, const std::string& to,
                                        std::string* fail_reason) {
    // 原子交换：先尝试 rename；跨设备/已存在目标时回退为「移除目标 + rename」
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) return true;
    ec.clear();
    // 目标已存在：先移除再 rename
    if (!remove_tree(to, fail_reason)) return false;
    fs::rename(from, to, ec);
    if (ec) {
        if (fail_reason) *fail_reason = "rename_failed:" + ec.message();
        return false;
    }
    return true;
}

bool FilesystemUpdatePlatform::prepare(const UpdateTask& task, const std::string& artifact_path,
                                       std::string* candidate_release, std::string* fail_reason) {
    if (install_root_.empty()) {
        if (fail_reason) *fail_reason = "no_install_root";
        return false;
    }
    std::error_code ec;
    if (!fs::exists(artifact_path, ec) || ec) {
        if (fail_reason) *fail_reason = "artifact_missing";
        return false;
    }
    if (fs::file_size(artifact_path, ec) == 0 || ec) {
        if (fail_reason) *fail_reason = "artifact_empty";
        return false;
    }
    // 复制 artifact 到 staging（保留原文件名便于平台安装命令识别格式）
    if (!remove_tree(staging_dir_, fail_reason)) return false;
    fs::create_directories(staging_dir_, ec);
    ec.clear();
    const std::string staged_file =
        (fs::path(staging_dir_) / fs::path(artifact_path).filename()).string();
    fs::copy_file(artifact_path, staged_file, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (fail_reason) *fail_reason = "stage_copy_failed:" + ec.message();
        return false;
    }
    if (!write_version_marker(staging_dir_, task.target_version, fail_reason)) return false;

    prepared_version_ = task.target_version;
    prepared_path_ = staged_file;
    if (candidate_release) *candidate_release = encode_release(task.target_version, staging_dir_);
    return true;
}

bool FilesystemUpdatePlatform::install(const UpdateTask& /*task*/,
                                       const std::string& candidate_release,
                                       std::string* fail_reason) {
    std::string ver, path;
    if (!decode_release(candidate_release, &ver, &path)) {
        if (fail_reason) *fail_reason = "bad_candidate";
        return false;
    }
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        if (fail_reason) *fail_reason = "candidate_missing";
        return false;
    }
    // 备份当前安装目录
    if (!remove_tree(backup_dir_, fail_reason)) return false;
    if (!copy_tree(install_root_, backup_dir_, fail_reason)) return false;
    // 原子替换：install_root → staging
    if (!swap_dir(path, install_root_, fail_reason)) {
        // 失败恢复：把 backup 换回 install_root
        std::string tmp;
        remove_tree(install_root_, &tmp);
        copy_tree(backup_dir_, install_root_, &tmp);
        return false;
    }
    running_version_ = ver;
    return true;
}

bool FilesystemUpdatePlatform::verify(const UpdateTask& task,
                                      const std::string& candidate_release,
                                      std::string* fail_reason) {
    std::string ver, path;
    if (!decode_release(candidate_release, &ver, &path)) {
        if (fail_reason) *fail_reason = "bad_candidate";
        return false;
    }
    (void)path;
    std::error_code ec;
    if (!fs::exists(install_root_, ec) || ec) {
        if (fail_reason) *fail_reason = "install_root_missing";
        return false;
    }
    // 版本标记必须匹配目标版本
    std::string installed;
    if (!read_version(install_root_, &installed)) {
        if (fail_reason) *fail_reason = "version_marker_missing";
        return false;
    }
    if (installed != task.target_version) {
        if (fail_reason) *fail_reason = "version_mismatch";
        return false;
    }
    return true;
}

bool FilesystemUpdatePlatform::restore(const std::string& previous_release,
                                       std::string* fail_reason) {
    std::string ver, path;
    if (!decode_release(previous_release, &ver, &path)) {
        if (fail_reason) *fail_reason = "bad_previous";
        return false;
    }
    (void)path;
    std::error_code ec;
    if (!fs::exists(backup_dir_, ec) || ec) {
        if (fail_reason) *fail_reason = "backup_missing";
        return false;
    }
    // 把 backup 换回 install_root
    if (!swap_dir(backup_dir_, install_root_, fail_reason)) return false;
    if (!ver.empty()) running_version_ = ver;
    return true;
}

}  // namespace calldesk::updater
