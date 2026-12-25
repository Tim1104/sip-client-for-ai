// SPDX-License-Identifier: GPL-3.0-or-later
// i18n 骨架：默认 zh-CN，en 为 P2 全量（PRD 9.4）。UI 文案统一走 tr(key)。
#pragma once

#include <string>

namespace calldesk::i18n {

// 导航页面标题 / 副标题（PRD 4.3）
struct ViewMeta {
    const char* id;
    const char* title;
    const char* sub;
};
const ViewMeta& view_meta(const std::string& view_id);

// 返回当前语言下的文案；缺失时回退 key 本身（便于发现漏翻）
std::string tr(const std::string& key);
void set_language(const std::string& lang);
const std::string& language();

}  // namespace calldesk::i18n
