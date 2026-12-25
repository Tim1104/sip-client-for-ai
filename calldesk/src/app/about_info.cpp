// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/about_info.h"

namespace calldesk {

BuildInfo build_info() { return BuildInfo{}; }

std::string version_display() {
    BuildInfo b = build_info();
    return "v" + b.version + " (build " + b.build + ")";
}

std::string about_notice_text() {
    BuildInfo b = build_info();
    return std::string("CallDesk AI Desktop ") + version_display() + "\n\n" +
           "本客户端整体以 GNU General Public License v3.0 or later（GPL-3.0-or-later）开源发布，"
           "随包附 LICENSE（GPLv3 全文）。\n\n"
           "SIP 栈：PJSIP 2.14+（GPLv2-or-later），许可说明见 COPYING.PJSIP 与 "
           "third_party/licenses/。\n\n"
           "第三方组件与许可清单见 THIRD-PARTY-NOTICES.md（Qt 6、OpenSSL 3、Opus、SQLite 等，"
           "均为 GPLv3 兼容许可）。\n\n"
           "对应源码与修改过的 pjproject 补丁（如有）可在以下地址获取：" + b.source_url + "\n\n"
           "本程序不提供任何担保；你可依据 GPLv3 自由再分发与修改本程序。"
           "「CallDesk AI」名称与 Logo 不在 GPL 授权范围内。";
}

}  // namespace calldesk
