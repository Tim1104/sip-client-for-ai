// SPDX-License-Identifier: GPL-3.0-or-later
#include "sip/account_repository.h"

#include <algorithm>

#include "core/json.h"
#include "sip/account_rules.h"

namespace calldesk::sip {

AccountRepository::AccountRepository(Database& db, Keychain& keychain)
    : db_(db), keychain_(keychain) {}

std::string AccountRepository::next_id() {
    int64_t max_n = 0;
    auto rows = db_.query_rows("SELECT id FROM accounts;");
    for (const auto& row : rows) {
        const std::string id = row[0].as_text();
        if (id.rfind("acc_", 0) == 0) {
            try {
                max_n = std::max(max_n, static_cast<int64_t>(std::stoll(id.substr(4))));
            } catch (...) {
            }
        }
    }
    return "acc_" + std::to_string(max_n + 1);
}

void AccountRepository::row_to_account(const SqlRow& row, Account& acc) const {
    acc.id = row[0].as_text();
    acc.name = row[1].as_text();
    acc.type = row[2].as_text();
    acc.enabled = row[3].as_bool();
    acc.is_default_outbound = row[4].as_bool();
    acc.display = row[5].as_text();
    acc.username = row[6].as_text();
    acc.secret_ref = row[7].as_text();
    acc.domain = row[8].as_text();
    acc.server = row[9].as_text();
    acc.transport = transport_from_string(row[10].as_text());
    acc.srtp = srtp_from_string(row[11].as_text());
    acc.reg_expires = static_cast<int>(row[12].as_int(300));
    acc.keepalive = static_cast<int>(row[13].as_int(30));
    acc.stun = row[14].as_text();
    acc.srv_on = row[15].as_bool();
    acc.srv_domain = row[16].as_text();
    acc.srv_mode = srv_mode_from_string(row[17].as_text());
    acc.ob_on = row[18].as_bool();
    acc.ob_proxy = row[19].as_text();
    acc.ob_auth = proxy_auth_from_string(row[20].as_text());
    acc.ob_media = proxy_media_from_string(row[21].as_text());
    acc.ob_username = row[22].as_text();
    acc.ob_secret_ref = row[23].as_text();
    acc.codecs.clear();
    Json codecs;
    if (Json::parse(row[24].as_text(), codecs) && codecs.is_array()) {
        for (const auto& c : codecs.items()) acc.codecs.push_back(c.str());
    }
    if (acc.codecs.empty()) acc.codecs = {"PCMA", "opus", "G722", "PCMU"};
    acc.prefix = row[25].as_text();
    acc.max_concurrency = static_cast<int>(row[26].as_int(1));
    acc.auto_answer = row[27].as_bool();
    acc.ai_auto_receive = row[28].as_bool();
}

std::vector<Account> AccountRepository::list_all() {
    std::vector<Account> out;
    auto rows = db_.query_rows(
        "SELECT id,name,type,enabled,is_default_outbound,display,username,secret_ref,domain,"
        "server,transport,srtp,reg_expires,keepalive,stun,srv_on,srv_domain,srv_mode,ob_on,"
        "ob_proxy,ob_auth,ob_media,ob_username,ob_secret_ref,codecs,prefix,max_concurrency,"
        "auto_answer,ai_auto_receive FROM accounts ORDER BY created_at, id;");
    for (const auto& row : rows) {
        if (row.size() < 29) continue;
        Account acc;
        row_to_account(row, acc);
        out.push_back(acc);
    }
    return out;
}

bool AccountRepository::get(const std::string& id, Account& out) {
    auto rows = db_.query_rows(
        "SELECT id,name,type,enabled,is_default_outbound,display,username,secret_ref,domain,"
        "server,transport,srtp,reg_expires,keepalive,stun,srv_on,srv_domain,srv_mode,ob_on,"
        "ob_proxy,ob_auth,ob_media,ob_username,ob_secret_ref,codecs,prefix,max_concurrency,"
        "auto_answer,ai_auto_receive FROM accounts WHERE id = ?;",
        {SqlValue::text(id)});
    if (rows.empty() || rows[0].size() < 29) return false;
    row_to_account(rows[0], out);
    return true;
}

bool AccountRepository::save(Account& acc, const std::string& password, std::string* error) {
    const auto v = validate_account(acc);
    if (!v.ok) {
        if (error) *error = v.message;
        return false;
    }
    const bool is_new =
        acc.id.empty() ||
        db_.query_int("SELECT COUNT(*) FROM accounts WHERE id = ?;", {SqlValue::text(acc.id)}) ==
            0;
    if (acc.id.empty()) {
        acc.id = next_id();
        acc.secret_ref = secret_ref(acc.id);
    } else {
        acc.secret_ref = secret_ref(acc.id);
    }
    if (is_new) {
        // 第一条线路自动成为默认外呼线路
        const int64_t count = db_.query_int("SELECT COUNT(*) FROM accounts;");
        if (count == 0) acc.is_default_outbound = true;
        if (acc.is_default_outbound) {
            db_.exec("UPDATE accounts SET is_default_outbound = 0;");
        }
        Json codecs = Json::array();
        for (const auto& c : acc.codecs) codecs.push_back(c);
        const int64_t now = 0;
        const bool ok = db_.exec(
            "INSERT INTO accounts(id,name,type,enabled,is_default_outbound,display,username,"
            "secret_ref,domain,server,transport,srtp,reg_expires,keepalive,stun,srv_on,srv_domain,"
            "srv_mode,ob_on,ob_proxy,ob_auth,ob_media,ob_username,ob_secret_ref,codecs,prefix,"
            "max_concurrency,auto_answer,ai_auto_receive,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            {SqlValue::text(acc.id), SqlValue::text(acc.name), SqlValue::text(acc.type),
             SqlValue::boolean(acc.enabled), SqlValue::boolean(acc.is_default_outbound),
             SqlValue::text(acc.display), SqlValue::text(acc.username),
             SqlValue::text(acc.secret_ref), SqlValue::text(acc.domain),
             SqlValue::text(acc.server), SqlValue::text(to_string(acc.transport)),
             SqlValue::text(to_string(acc.srtp)), SqlValue::integer(acc.reg_expires),
             SqlValue::integer(acc.keepalive), SqlValue::text(acc.stun),
             SqlValue::boolean(acc.srv_on), SqlValue::text(acc.srv_domain),
             SqlValue::text(to_string(acc.srv_mode)), SqlValue::boolean(acc.ob_on),
             SqlValue::text(acc.ob_proxy), SqlValue::text(to_string(acc.ob_auth)),
             SqlValue::text(to_string(acc.ob_media)), SqlValue::text(acc.ob_username),
             SqlValue::text(acc.ob_secret_ref), SqlValue::text(codecs.canonical()),
             SqlValue::text(acc.prefix), SqlValue::integer(acc.max_concurrency),
             SqlValue::boolean(acc.auto_answer), SqlValue::boolean(acc.ai_auto_receive),
             SqlValue::integer(now), SqlValue::integer(now)},
            error);
        if (!ok) return false;
    } else {
        if (acc.is_default_outbound) {
            db_.exec("UPDATE accounts SET is_default_outbound = 0;");
        }
        Json codecs = Json::array();
        for (const auto& c : acc.codecs) codecs.push_back(c);
        const bool ok = db_.exec(
            "UPDATE accounts SET name=?,type=?,enabled=?,is_default_outbound=?,display=?,"
            "username=?,secret_ref=?,domain=?,server=?,transport=?,srtp=?,reg_expires=?,"
            "keepalive=?,stun=?,srv_on=?,srv_domain=?,srv_mode=?,ob_on=?,ob_proxy=?,ob_auth=?,"
            "ob_media=?,ob_username=?,ob_secret_ref=?,codecs=?,prefix=?,max_concurrency=?,"
            "auto_answer=?,ai_auto_receive=? WHERE id=?",
            {SqlValue::text(acc.name), SqlValue::text(acc.type), SqlValue::boolean(acc.enabled),
             SqlValue::boolean(acc.is_default_outbound), SqlValue::text(acc.display),
             SqlValue::text(acc.username), SqlValue::text(acc.secret_ref),
             SqlValue::text(acc.domain), SqlValue::text(acc.server),
             SqlValue::text(to_string(acc.transport)), SqlValue::text(to_string(acc.srtp)),
             SqlValue::integer(acc.reg_expires), SqlValue::integer(acc.keepalive),
             SqlValue::text(acc.stun), SqlValue::boolean(acc.srv_on),
             SqlValue::text(acc.srv_domain), SqlValue::text(to_string(acc.srv_mode)),
             SqlValue::boolean(acc.ob_on), SqlValue::text(acc.ob_proxy),
             SqlValue::text(to_string(acc.ob_auth)), SqlValue::text(to_string(acc.ob_media)),
             SqlValue::text(acc.ob_username), SqlValue::text(acc.ob_secret_ref),
             SqlValue::text(codecs.canonical()), SqlValue::text(acc.prefix),
             SqlValue::integer(acc.max_concurrency), SqlValue::boolean(acc.auto_answer),
             SqlValue::boolean(acc.ai_auto_receive), SqlValue::text(acc.id)},
            error);
        if (!ok) return false;
    }
    if (!password.empty()) {
        if (!keychain_.set(secret_key(acc.id), password)) {
            if (error) *error = "凭证写入系统钥匙串失败";
            return false;
        }
    }
    return true;
}

bool AccountRepository::remove(const std::string& id, std::string* error) {
    Account acc;
    if (!get(id, acc)) {
        if (error) *error = "线路不存在";
        return false;
    }
    if (acc.is_default_outbound) {
        if (error) *error = "默认外呼线路不可删除，请先切换默认外呼线路";
        return false;
    }
    db_.exec("DELETE FROM accounts WHERE id = ?;", {SqlValue::text(id)});
    keychain_.remove(secret_key(id));
    return true;
}

bool AccountRepository::set_default_outbound(const std::string& id, std::string* error) {
    if (db_.query_int("SELECT COUNT(*) FROM accounts WHERE id = ?;", {SqlValue::text(id)}) == 0) {
        if (error) *error = "线路不存在";
        return false;
    }
    db_.exec("UPDATE accounts SET is_default_outbound = 0;");
    db_.exec("UPDATE accounts SET is_default_outbound = 1 WHERE id = ?;", {SqlValue::text(id)});
    return true;
}

std::string AccountRepository::default_outbound_id() {
    auto rows = db_.query_rows("SELECT id FROM accounts WHERE is_default_outbound = 1 LIMIT 1;");
    return rows.empty() ? std::string() : rows[0][0].as_text();
}

bool AccountRepository::password(const std::string& id, std::string& out) const {
    return keychain_.get(secret_key(id), out);
}

}  // namespace calldesk::sip
