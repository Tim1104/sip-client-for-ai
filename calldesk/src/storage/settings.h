// SPDX-License-Identifier: GPL-3.0-or-later
// 设置模型（settings 表：按顶层分区存 JSON；默认值见 PRD 7.8.3）
// 凭证只保存钥匙串引用（*_ref），明文永不进入本存储
#pragma once

#include <string>

#include "core/json.h"
#include "storage/database.h"

namespace calldesk {

class SettingsStore {
public:
    explicit SettingsStore(Database& db);

    // 从数据库加载（与默认值深合并）
    bool load(std::string* error = nullptr);
    // 保存指定顶层分区（如 "ai" / "telemetry"）
    bool save_section(const std::string& section, std::string* error = nullptr);

    Json get(const std::string& dotted_path) const;
    std::string get_string(const std::string& dotted_path, const std::string& def = "") const;
    int get_int(const std::string& dotted_path, int def = 0) const;
    bool get_bool(const std::string& dotted_path, bool def = false) const;
    // 修改内存中的值并立即持久化其顶层分区
    bool set(const std::string& dotted_path, const Json& value, std::string* error = nullptr);

    const Json& root() const { return root_; }

    // PRD 7.8.3 默认设置
    static Json defaults();

    // 钥匙串引用键（与 PRD 7.8.3 一致）
    static constexpr const char* kAiKeyRef = "keychain://ai.api_key";
    static constexpr const char* kMailPassRef = "keychain://mail.smtp.pass";
    static constexpr const char* kTeleTokenRef = "keychain://relay.node_token";

private:
    static void merge_into(Json& base, const Json& overlay);
    static std::string top_section(const std::string& dotted);

    Database& db_;
    Json root_ = Json::object();
};

}  // namespace calldesk
