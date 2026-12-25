// SPDX-License-Identifier: GPL-3.0-or-later
// 账号仓库（SQLite accounts 表 + 钥匙串密码引用，PRD 7.8.1 / 6.8）
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "sip/sip_types.h"
#include "storage/database.h"
#include "storage/keychain.h"

namespace calldesk::sip {

class AccountRepository {
public:
    AccountRepository(Database& db, Keychain& keychain);

    std::vector<Account> list_all();
    bool get(const std::string& id, Account& out);
    // 新增或更新；password 为空表示保留原密码（更新时）。校验失败返回 false 并填 error。
    bool save(Account& acc, const std::string& password, std::string* error);
    // 删除；默认外呼线路不可删除（error 说明原因）
    bool remove(const std::string& id, std::string* error);
    bool set_default_outbound(const std::string& id, std::string* error);
    std::string default_outbound_id();
    // 读取密码（只用于交给 SIP 栈 / 测试连接，不落日志）
    bool password(const std::string& id, std::string& out) const;
    static std::string secret_key(const std::string& id) { return "sip." + id; }
    static std::string secret_ref(const std::string& id) { return "keychain://sip." + id; }

private:
    void row_to_account(const SqlRow& row, Account& acc) const;
    std::string next_id();

    Database& db_;
    Keychain& keychain_;
};

}  // namespace calldesk::sip
