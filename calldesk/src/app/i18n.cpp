// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/i18n.h"

#include <map>
#include <vector>

namespace calldesk::i18n {
namespace {

std::string g_language = "zh-CN";

const std::vector<ViewMeta>& all_views() {
    static const std::vector<ViewMeta> kViews = {
        {"dialer", "拨号工作台", "选择线路，发起人工外呼"},
        {"call", "通话中", "实时查看通话状态、控制通话与 AI 接管"},
        {"history", "通话记录", "查看全部呼入、呼出与未接记录"},
        {"recordings", "录音与转写", "录音留存、全文转写与 AI 摘要"},
        {"contacts", "联系人", "客户、同事与 AI 白名单"},
        {"accounts", "账号与线路", "配置 PBX 分机与运营商 SIP Trunk，支持多账号同时在线"},
        {"ai", "AI 接入", "AI 按需连接策略、自动接待、转人工目标与语音设置"},
        {"settings", "设置",
         "音频设备、录音留存、通知、邮件推送、遥测与远程管理、日志与诊断、软件更新与快捷键"},
    };
    return kViews;
}

const std::map<std::string, std::string>& zh_cn() {
    static const std::map<std::string, std::string> kStrings = {
        {"app.name", "CallDesk AI"},
        {"app.subtitle", "AI 呼叫中心工作台"},
        {"nav.section.workbench", "工作台"},
        {"nav.section.manage", "管理"},
        {"nav.dialer", "拨号工作台"},
        {"nav.call", "通话中"},
        {"nav.history", "通话记录"},
        {"nav.recordings", "录音与转写"},
        {"nav.contacts", "联系人"},
        {"nav.accounts", "账号与线路"},
        {"nav.ai", "AI 接入"},
        {"nav.settings", "设置"},
        {"ai.idle", "AI 空闲 · 按需连接"},
        {"state.idle", "空闲"},
        {"state.busy", "通话中"},
        {"ai.testing", "AI 测试连接中…"},
        {"ai.connected", "AI 通话中 · 已连接"},
        {"ai.manual", "AI 未连接 · 人工通话中"},
        {"toast.muted", "麦克风已静音"},
        {"toast.unmuted", "已取消静音"},
        {"toast.hold", "通话已保持，客户正在等待"},
        {"toast.resume", "已恢复通话"},
        {"toast.call_ended", "通话已结束，AI 连接已自动断开，录音与转写已保存"},
        {"toast.call_ended_no_ai", "通话已结束，录音已保存至「录音与转写」"},
        {"toast.settings_saved", "设置已保存"},
        {"about.title", "关于 CallDesk AI"},
        {"about.license", "本客户端以 GNU GPL v3（GPL-3.0-or-later）开源发布"},
        {"about.sip_license", "SIP 栈：PJSIP 2.14+（GPLv2-or-later）"},
        {"about.source", "获取对应源码：随安装包发布的源码归档或公开代码仓库"},
    };
    return kStrings;
}

const std::map<std::string, std::string>& en_us() {
    static const std::map<std::string, std::string> kStrings = {
        {"app.name", "CallDesk AI"},
        {"app.subtitle", "AI Call Center Workbench"},
        {"nav.section.workbench", "Workbench"},
        {"nav.section.manage", "Manage"},
        {"nav.dialer", "Dialer"},
        {"nav.call", "Call"},
        {"nav.history", "History"},
        {"nav.recordings", "Recordings"},
        {"nav.contacts", "Contacts"},
        {"nav.accounts", "Accounts & Lines"},
        {"nav.ai", "AI Access"},
        {"nav.settings", "Settings"},
        {"about.title", "About CallDesk AI"},
        {"about.license", "This client is released under GNU GPL v3 (GPL-3.0-or-later)"},
        {"about.sip_license", "SIP stack: PJSIP 2.14+ (GPLv2-or-later)"},
        {"about.source", "Corresponding source: release source archive or public repository"},
    };
    return kStrings;
}

}  // namespace

const ViewMeta& view_meta(const std::string& view_id) {
    for (const auto& v : all_views()) {
        if (view_id == v.id) return v;
    }
    return all_views()[0];
}

void set_language(const std::string& lang) {
    g_language = (lang == "en" || lang == "en-US") ? "en" : "zh-CN";
}

const std::string& language() { return g_language; }

std::string tr(const std::string& key) {
    const auto& table = (g_language == "en") ? en_us() : zh_cn();
    auto it = table.find(key);
    return it == table.end() ? key : it->second;
}

}  // namespace calldesk::i18n
