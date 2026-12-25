// SPDX-License-Identifier: GPL-3.0-or-later
// 版本信息与「关于」页开源声明（PRD 3.3.5 第 1 条、6.10.8）
#pragma once

#include <string>

namespace calldesk {

#ifndef CALLDESK_VERSION
#define CALLDESK_VERSION "0.1.0"
#endif
#ifndef CALLDESK_BUILD
#define CALLDESK_BUILD "20261225"
#endif
#ifndef CALLDESK_SOURCE_URL
// 发布时由构建参数 -DCALLDESK_SOURCE_URL=... 覆盖为对应 tag 的源码地址
#define CALLDESK_SOURCE_URL "https://gitee.com/calldesk/calldesk"
#endif

struct BuildInfo {
    std::string version = CALLDESK_VERSION;
    std::string build = CALLDESK_BUILD;
    std::string source_url = CALLDESK_SOURCE_URL;
};

BuildInfo build_info();
std::string version_display();  // "v1.0.0 (build 20261225)" 形式

// 「关于」弹窗正文：GPLv3、PJSIP 许可、第三方声明与源码获取地址
std::string about_notice_text();

}  // namespace calldesk
