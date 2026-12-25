// SPDX-License-Identifier: GPL-3.0-or-later
// 极简 ZIP 写入/读取（store 无压缩、UTF-8 文件名）：诊断包（PRD 7.7.3）等本机归档用，无第三方依赖。
#pragma once

#include <string>
#include <vector>

namespace calldesk::diagnostics {

struct ZipEntry {
    std::string name;  // 相对路径（如 logs/call.log）
    std::string data;
};

// 覆盖写入 zip 文件；失败返回 false 并填写 error
bool write_zip_file(const std::string& path, const std::vector<ZipEntry>& entries,
                    std::string* error = nullptr);

// 读回本模块写出的 store 方式 zip（单测/自检用）；失败返回 false
bool read_zip_file(const std::string& path, std::vector<ZipEntry>* entries,
                   std::string* error = nullptr);

}  // namespace calldesk::diagnostics
