// SPDX-License-Identifier: GPL-3.0-or-later
// 联系人仓库：客户/VIP/同事 CRUD、CSV 导入导出（防公式注入）、「可接 AI 转人工」开关与默认目标回退、
// transfer_to_contact 候选与匹配（PRD 6.7 / 7.3.8）
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "storage/database.h"

namespace calldesk {

class SettingsStore;

struct Contact {
    std::string id;
    std::string name;
    std::string number;
    std::string type = "customer";  // customer | vip | colleague（个人/企业客户统一归 customer）
    std::string company;
    std::string title;
    std::string ext;          // 同事分机（3–6 位数字）
    std::string group_name;   // 技能组
    bool ai_handover = false; // 可接 AI 转人工（仅同事）
    bool ai_whitelist = false;
    std::vector<std::string> tags;
    std::string note;
    std::string extra = "{}";  // 扩展字段 JSON（如城市/客户编号/会员等级等本机可维护字段）
    int64_t created_at = 0;
    int64_t updated_at = 0;
    // 展示用（列表/详情）
    std::string label;  // 金卡 / VIP / 同事
};

struct ContactQuery {
    // all | customer（customer+vip）| vip | colleague | whitelist
    std::string tab = "all";
    std::string search;  // 姓名 / 号码 / 公司 / 分机
    int limit = 100;
    int offset = 0;
};

struct HandoverTarget {
    std::string ext;
    std::string name;
    bool builtin_queue = false;
};

struct ContactMatch {
    enum class Kind { Ok, Missing, Ambiguous, NotAvailable };
    Kind kind = Kind::NotAvailable;
    std::string ext;
    std::string name;
    std::string error;
    std::vector<std::string> candidates;  // "8002 王蕾" 形式
};

struct ContactImportResult {
    int imported = 0;
    int updated = 0;
    int duplicated = 0;
    int failed = 0;
    std::vector<std::string> errors;  // 行号与原因（截断前 20 条）
};

// 「可接 AI 转人工」开关结果
struct HandoverToggleResult {
    bool ok = false;
    bool default_fell_back = false;  // 关闭时该同事原为默认目标 → 回退 8005
    std::string toast;
    std::string error;
};

constexpr const char* kBuiltinQueueExt = "8005";
constexpr const char* kBuiltinQueueName = "客服二组";

class ContactRepository {
public:
    // settings 可为空：非空时关闭 aiHandover 会检查并回退默认转人工目标
    ContactRepository(Database& db, SettingsStore* settings = nullptr);

    bool save(Contact& c, std::string* error = nullptr);
    bool remove(const std::string& id, std::string* error = nullptr);
    bool get(const std::string& id, Contact& out);
    bool find_by_number(const std::string& number, Contact& out);
    std::vector<Contact> list(const ContactQuery& q);
    int count(const ContactQuery& q);

    // 开启/关闭「可接 AI 转人工」；关闭当前默认目标时回退 8005 并给出 Toast 文案
    HandoverToggleResult set_ai_handover(const std::string& id, bool enabled, int64_t now_ms);

    // AI 转人工目标候选：内置队列 8005（第一） + 开启 aiHandover 的同事（按分机升序）
    std::vector<HandoverTarget> handover_targets();
    // transfer_to_contact 解析：分机精确匹配 → 姓名精确匹配 → 姓名唯一前缀/包含匹配
    ContactMatch resolve_ai_transfer_contact(const std::string& query);

    // CSV 导入（表头：姓名,号码,类型,公司,分机,技能组,备注,标签；同号码/同分机更新）
    ContactImportResult import_csv(const std::string& csv_text, int64_t now_ms);
    // CSV 导出（UTF-8 BOM；对公式前缀单元格加 '）
    static std::string export_csv(const std::vector<Contact>& rows);

private:
    static Contact row_to_contact(const SqlRow& row);
    static std::vector<std::string> split_tags(const std::string& s);
    static std::string join_tags(const std::vector<std::string>& tags);
    static std::string normalize_type(const std::string& t);

    Database& db_;
    SettingsStore* settings_;
};

}  // namespace calldesk
