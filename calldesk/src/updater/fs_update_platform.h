// SPDX-License-Identifier: GPL-3.0-or-later
// 文件系统更新平台实现（PRD 7.6.3 / 7.6.5）：在「独立安装目录」上执行 prepare / install /
// verify / restore 的通用文件操作（备份旧版本 → 原子替换 → 校验 → 回滚），跨平台（std::filesystem）。
// 平台特有的解压（dmg 挂载 / msi / deb / AppImage）与重启由外部命令回调提供（restart_cmd），
// 未提供时降级为「替换文件但不自动重启」（由主程序/守护进程完成切换与重启）。
#pragma once

#include <functional>
#include <string>

#include "updater/update_engine.h"

namespace calldesk::updater {

// 真实文件系统安装器：把下载并校验过的 artifact 应用到 install_root 目录。
// - prepare：校验 artifact、复制到 staging 目录，候选身份 = staging 路径；
// - install：备份 install_root → install_root.backup，原子替换为 staging；
// - verify：校验 install_root 存在且版本标记匹配；
// - restore：把 backup 原子换回 install_root。
class FilesystemUpdatePlatform : public IUpdatePlatform {
public:
    using RestartFn = std::function<bool()>;

    // install_root：应用安装根目录（macOS 为 .app bundle 或安装目录；Windows/Linux 为安装目录）。
    // restart_cmd：可选，替换成功后触发重启（如 spawn 独立更新器/守护）；返回 false 视为失败。
    FilesystemUpdatePlatform(std::string install_root, RestartFn restart_cmd = RestartFn());

    std::string current_release() override;
    bool prepare(const UpdateTask& task, const std::string& artifact_path,
                 std::string* candidate_release, std::string* fail_reason) override;
    bool install(const UpdateTask& task, const std::string& candidate_release,
                 std::string* fail_reason) override;
    bool verify(const UpdateTask& task, const std::string& candidate_release,
                std::string* fail_reason) override;
    bool restore(const std::string& previous_release, std::string* fail_reason) override;

    // 观测：测试用
    const std::string& install_root() const { return install_root_; }
    const std::string& staging_dir() const { return staging_dir_; }
    const std::string& backup_dir() const { return backup_dir_; }
    const std::string& version_marker() const { return version_marker_; }

private:
    bool write_version_marker(const std::string& dir, const std::string& version,
                              std::string* fail_reason);
    bool read_version(const std::string& dir, std::string* out);
    bool copy_tree(const std::string& from, const std::string& to, std::string* fail_reason);
    bool remove_tree(const std::string& dir, std::string* fail_reason);
    bool swap_dir(const std::string& from, const std::string& to, std::string* fail_reason);

    std::string install_root_;
    RestartFn restart_cmd_;
    std::string staging_dir_;
    std::string backup_dir_;
    std::string version_marker_ = ".calldesk-version";
    std::string running_version_;
    std::string prepared_version_;
    std::string prepared_path_;
};

}  // namespace calldesk::updater
