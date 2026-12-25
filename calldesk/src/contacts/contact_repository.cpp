// SPDX-License-Identifier: GPL-3.0-or-later
#include "contacts/contact_repository.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

#include "core/format.h"
#include "core/json.h"
#include "core/rules/config_rules.h"
#include "storage/settings.h"

namespace calldesk {

namespace {

std::string like_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '%' || c == '_' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

std::string digits_only(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c >= '0' && c <= '9') out.push_back(c);
    }
    return out;
}

std::string csv_safe(const std::string& cell) {
    if (cell.empty()) return cell;
    const char c = cell[0];
    if (c == '=' || c == '+' || c == '-' || c == '@' || c == '\t' || c == '\r') {
        return "'" + cell;
    }
    return cell;
}

std::string csv_escape(const std::string& cell) {
    const std::string safe = csv_safe(cell);
    if (safe.find_first_of(",\"\r\n") == std::string::npos) return safe;
    std::string out = "\"";
    for (char c : safe) {
        if (c == '"') out.push_back('"');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

// 解析一行 CSV（支持引号转义与引号内逗号）
std::vector<std::string> parse_csv_line(const std::string& line) {
    std::vector<std::string> out;
    std::string cur;
    bool in_quote = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (in_quote) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    cur.push_back('"');
                    ++i;
                } else {
                    in_quote = false;
                }
            } else {
                cur.push_back(c);
            }
        } else if (c == '"') {
            in_quote = true;
        } else if (c == ',') {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

// 去掉开头公式前缀（导入时防止把危险单元格原样带库）
std::string strip_formula_prefix(std::string s) {
    if (!s.empty() && (s[0] == '=' || s[0] == '+' || s[0] == '@' || s[0] == '\t' || s[0] == '\r')) {
        s.erase(0, 1);
    }
    return s;
}

}  // namespace

std::vector<std::string> ContactRepository::split_tags(const std::string& s) {
    std::vector<std::string> out;
    if (s.empty()) return out;
    Json j;
    if (Json::parse(s, j) && j.is_array()) {
        for (const Json& it : j.items()) {
            if (it.is_string() && !it.as_string().empty()) out.push_back(it.as_string());
        }
        return out;
    }
    // 兼容逗号分隔
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = rules::trim(item);
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

std::string ContactRepository::join_tags(const std::vector<std::string>& tags) {
    Json arr = Json::array();
    for (const auto& t : tags) arr.push_back(Json(t));
    return arr.dump();
}

std::string ContactRepository::normalize_type(const std::string& t) {
    const std::string v = rules::trim(t);
    if (v == "vip" || v == "VIP" || v == "VIP 客户") return "vip";
    if (v == "colleague" || v == "同事") return "colleague";
    if (v == "customer" || v == "个人客户" || v == "企业客户" || v == "客户") return "customer";
    return "customer";
}

Contact ContactRepository::row_to_contact(const SqlRow& r) {
    Contact c;
    c.id = r[0].as_text();
    c.name = r[1].as_text();
    c.number = r[2].as_text();
    c.type = r[3].as_text();
    c.company = r[4].as_text();
    c.title = r[5].as_text();
    c.ext = r[6].as_text();
    c.group_name = r[7].as_text();
    c.ai_handover = r[8].as_int() != 0;
    c.ai_whitelist = r[9].as_int() != 0;
    c.tags = split_tags(r[10].as_text());
    c.note = r[11].as_text();
    c.extra = r[12].as_text();
    c.created_at = r[13].as_int();
    c.updated_at = r[14].as_int();
    if (c.type == "vip") {
        c.label = "VIP";
    } else if (c.type == "colleague") {
        c.label = "同事";
    }
    return c;
}

ContactRepository::ContactRepository(Database& db, SettingsStore* settings)
    : db_(db), settings_(settings) {}

bool ContactRepository::save(Contact& c, std::string* error) {
    c.name = rules::trim(c.name);
    c.number = rules::trim(c.number);
    c.ext = rules::trim(c.ext);
    c.company = rules::trim(c.company);
    c.group_name = rules::trim(c.group_name);
    c.type = normalize_type(c.type);
    if (c.name.empty()) {
        if (error) *error = "请填写联系人姓名";
        return false;
    }
    if (c.type == "colleague") {
        if (!c.ext.empty() && !is_extension_number(c.ext)) {
            if (error) *error = "同事分机号应为 3–6 位数字";
            return false;
        }
        if (c.ext.empty() && c.number.empty()) {
            if (error) *error = "同事需填写分机号";
            return false;
        }
    } else {
        if (c.number.empty()) {
            if (error) *error = "请填写手机或座机号码";
            return false;
        }
        if (!is_valid_dial_number(c.number)) {
            if (error) *error = "号码格式不正确";
            return false;
        }
        // 客户不参与 AI 转人工候选
        c.ai_handover = false;
    }
    if (!c.ai_handover) c.ai_handover = false;
    // 号码重复提示（只校验不同类型间的重复）
    if (!c.number.empty()) {
        const auto dup = db_.query_rows(
            "SELECT id, type FROM contacts WHERE number = ? AND id != ?;",
            {SqlValue::text(c.number), SqlValue::text(c.id)});
        if (!dup.empty()) {
            if (error) *error = "该号码已存在联系人";
            return false;
        }
    }
    const int64_t now = c.updated_at > 0 ? c.updated_at : 0;
    if (c.id.empty()) {
        c.id = "ct_" + std::to_string(db_.query_int("SELECT COALESCE(MAX(rowid),0)+1 FROM contacts;"));
    }
    const bool exists =
        db_.query_int("SELECT COUNT(*) FROM contacts WHERE id = ?;", {SqlValue::text(c.id)}) > 0;
    SqlParams params = {SqlValue::text(c.name), SqlValue::text(c.number), SqlValue::text(c.type),
                        SqlValue::text(c.company), SqlValue::text(c.title), SqlValue::text(c.ext),
                        SqlValue::text(c.group_name), SqlValue::boolean(c.ai_handover),
                        SqlValue::boolean(c.ai_whitelist), SqlValue::text(join_tags(c.tags)),
                        SqlValue::text(c.note), SqlValue::text(c.extra.empty() ? "{}" : c.extra),
                        SqlValue::integer(now), SqlValue::text(c.id)};
    if (exists) {
        if (!db_.exec(
                "UPDATE contacts SET name=?, number=?, type=?, company=?, title=?, ext=?, group_name=?, "
                "ai_handover=?, ai_whitelist=?, tags=?, note=?, extra=?, updated_at=? WHERE id=?;",
                params, error)) {
            return false;
        }
        if (now == 0) {
            db_.exec("UPDATE contacts SET updated_at = CASE WHEN updated_at = 0 THEN created_at ELSE updated_at END WHERE id = ?;",
                     {SqlValue::text(c.id)});
        }
    } else {
        // 列顺序：id,name,number,type,company,title,ext,group_name,ai_handover,ai_whitelist,tags,note,extra,created_at,updated_at
        SqlParams ins = {SqlValue::text(c.id), SqlValue::text(c.name), SqlValue::text(c.number),
                         SqlValue::text(c.type), SqlValue::text(c.company), SqlValue::text(c.title),
                         SqlValue::text(c.ext), SqlValue::text(c.group_name),
                         SqlValue::boolean(c.ai_handover), SqlValue::boolean(c.ai_whitelist),
                         SqlValue::text(join_tags(c.tags)), SqlValue::text(c.note),
                         SqlValue::text(c.extra.empty() ? "{}" : c.extra), SqlValue::integer(now),
                         SqlValue::integer(now)};
        if (!db_.exec(
                "INSERT INTO contacts(id, name, number, type, company, title, ext, group_name, "
                "ai_handover, ai_whitelist, tags, note, extra, created_at, updated_at) "
                "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);",
                ins, error)) {
            return false;
        }
    }
    c.created_at = db_.query_int("SELECT created_at FROM contacts WHERE id = ?;",
                                 {SqlValue::text(c.id)});
    c.updated_at = db_.query_int("SELECT updated_at FROM contacts WHERE id = ?;",
                                 {SqlValue::text(c.id)});
    return true;
}

bool ContactRepository::remove(const std::string& id, std::string* error) {
    if (id.empty()) {
        if (error) *error = "缺少联系人 ID";
        return false;
    }
    return db_.exec("DELETE FROM contacts WHERE id = ?;", {SqlValue::text(id)}, error);
}

bool ContactRepository::get(const std::string& id, Contact& out) {
    const auto rows = db_.query_rows(
        "SELECT id, name, number, type, company, title, ext, group_name, ai_handover, ai_whitelist, "
        "tags, note, extra, created_at, updated_at FROM contacts WHERE id = ?;",
        {SqlValue::text(id)});
    if (rows.empty()) return false;
    out = row_to_contact(rows[0]);
    return true;
}

bool ContactRepository::find_by_number(const std::string& number, Contact& out) {
    const std::string n = rules::trim(number);
    if (n.empty()) return false;
    auto rows = db_.query_rows(
        "SELECT id, name, number, type, company, title, ext, group_name, ai_handover, ai_whitelist, "
        "tags, note, extra, created_at, updated_at FROM contacts WHERE number = ? LIMIT 1;",
        {SqlValue::text(n)});
    if (rows.empty()) {
        const std::string d = digits_only(n);
        if (d.empty() || d == n) return false;
        rows = db_.query_rows(
            "SELECT id, name, number, type, company, title, ext, group_name, ai_handover, ai_whitelist, "
            "tags, note, extra, created_at, updated_at FROM contacts WHERE number = ? LIMIT 1;",
            {SqlValue::text(d)});
    }
    if (rows.empty()) return false;
    out = row_to_contact(rows[0]);
    return true;
}

static std::string contact_where(const ContactQuery& q, SqlParams& params) {
    std::string w;
    auto add = [&w](const std::string& cond) {
        w += w.empty() ? " WHERE " : " AND ";
        w += cond;
    };
    if (q.tab == "customer") add("type IN ('customer','vip')");
    else if (q.tab == "vip") add("type = 'vip'");
    else if (q.tab == "colleague") add("type = 'colleague'");
    else if (q.tab == "whitelist") add("ai_whitelist = 1");
    if (!q.search.empty()) {
        const std::string like = "%" + like_escape(q.search) + "%";
        add("(name LIKE ? ESCAPE '\\' OR number LIKE ? ESCAPE '\\' OR company LIKE ? ESCAPE '\\' "
            "OR ext LIKE ? ESCAPE '\\')");
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
        params.push_back(SqlValue::text(like));
    }
    return w;
}

std::vector<Contact> ContactRepository::list(const ContactQuery& q) {
    SqlParams params;
    const std::string sql =
        "SELECT id, name, number, type, company, title, ext, group_name, ai_handover, ai_whitelist, "
        "tags, note, extra, created_at, updated_at FROM contacts" +
        contact_where(q, params) + " ORDER BY (type = 'colleague') DESC, name COLLATE NOCASE ASC LIMIT ? OFFSET ?;";
    params.push_back(SqlValue::integer(q.limit));
    params.push_back(SqlValue::integer(q.offset));
    const auto rows = db_.query_rows(sql, params);
    std::vector<Contact> out;
    out.reserve(rows.size());
    for (const SqlRow& r : rows) out.push_back(row_to_contact(r));
    return out;
}

int ContactRepository::count(const ContactQuery& q) {
    SqlParams params;
    const std::string sql = "SELECT COUNT(*) FROM contacts" + contact_where(q, params) + ";";
    return static_cast<int>(db_.query_int(sql, params));
}

HandoverToggleResult ContactRepository::set_ai_handover(const std::string& id, bool enabled,
                                                        int64_t /*now_ms*/) {
    HandoverToggleResult res;
    Contact c;
    if (!get(id, c)) {
        res.error = "联系人不存在";
        return res;
    }
    if (c.type != "colleague") {
        res.error = "仅同事可开启 AI 转人工";
        return res;
    }
    if (!c.ai_handover && enabled && c.ext.empty()) {
        res.error = "请先为该同事填写分机号";
        return res;
    }
    if (!db_.exec("UPDATE contacts SET ai_handover = ? WHERE id = ?;",
                  {SqlValue::boolean(enabled), SqlValue::text(id)})) {
        res.error = "保存失败";
        return res;
    }
    res.ok = true;
    if (!enabled) {
        // 若该同事恰为默认转人工目标 → 回退 8005
        if (settings_ && !c.ext.empty() && settings_->get_string("ai.handover_target") == c.ext) {
            settings_->set("ai.handover_target", Json(std::string(kBuiltinQueueExt)));
            res.default_fell_back = true;
            res.toast = "已关闭 " + c.name + " 的 AI 转人工，默认目标回退为 8005 · 客服二组";
        } else {
            res.toast = "已关闭 " + c.name + " 的 AI 转人工";
        }
    } else {
        res.toast = "已开启 " + c.name + " 的 AI 转人工";
    }
    return res;
}

std::vector<HandoverTarget> ContactRepository::handover_targets() {
    std::vector<HandoverTarget> out;
    out.push_back(HandoverTarget{kBuiltinQueueExt, kBuiltinQueueName, true});
    const auto rows = db_.query_rows(
        "SELECT ext, name FROM contacts WHERE type = 'colleague' AND ai_handover = 1 "
        "AND ext != '' ORDER BY LENGTH(ext) ASC, ext ASC;");
    for (const SqlRow& r : rows) {
        HandoverTarget t;
        t.ext = r[0].as_text();
        t.name = r[1].as_text();
        if (t.ext == kBuiltinQueueExt) continue;  // 内置队列已占位
        out.push_back(t);
    }
    return out;
}

ContactMatch ContactRepository::resolve_ai_transfer_contact(const std::string& query) {
    ContactMatch m;
    const std::string q = rules::trim(query);
    if (q.empty()) {
        m.kind = ContactMatch::Kind::Missing;
        m.error = "Missing required argument: contact";
        return m;
    }
    const auto all = handover_targets();
    auto label = [](const HandoverTarget& t) { return t.ext + " " + t.name; };
    // 1) 纯数字 3–6 位 → 按分机号精确匹配
    auto ok = [&m](const HandoverTarget& t) {
        m.kind = ContactMatch::Kind::Ok;
        m.ext = t.ext;
        m.name = t.name;
        return m;
    };
    if (is_extension_number(q)) {
        for (const auto& t : all) {
            if (t.ext == q) return ok(t);
        }
        m.kind = ContactMatch::Kind::NotAvailable;
        m.error = "Contact not available for AI transfer: " + q;
        return m;
    }
    // 2) 姓名精确匹配
    for (const auto& t : all) {
        if (t.name == q) return ok(t);
    }
    // 3) 姓名唯一前缀/包含匹配
    std::vector<const HandoverTarget*> hits;
    for (const auto& t : all) {
        if (t.name.find(q) != std::string::npos) hits.push_back(&t);
    }
    if (hits.size() == 1) return ok(*hits[0]);
    if (hits.size() > 1) {
        m.kind = ContactMatch::Kind::Ambiguous;
        m.error = "Ambiguous contact: " + q;
        for (const auto* t : hits) m.candidates.push_back(label(*t));
        return m;
    }
    m.kind = ContactMatch::Kind::NotAvailable;
    m.error = "Contact not available for AI transfer: " + q;
    return m;
}

std::string ContactRepository::export_csv(const std::vector<Contact>& rows) {
    std::string out = "\xEF\xBB\xBF";
    out += "姓名,号码,类型,公司,分机,技能组,可接AI转人工,AI白名单,标签,备注\r\n";
    for (const auto& c : rows) {
        std::string tags;
        for (size_t i = 0; i < c.tags.size(); ++i) {
            if (i) tags += "|";
            tags += c.tags[i];
        }
        out += csv_escape(c.name) + "," + csv_escape(c.number) + "," + csv_escape(c.type) + "," +
               csv_escape(c.company) + "," + csv_escape(c.ext) + "," + csv_escape(c.group_name) +
               "," + (c.ai_handover ? "1" : "0") + "," + (c.ai_whitelist ? "1" : "0") + "," +
               csv_escape(tags) + "," + csv_escape(c.note) + "\r\n";
    }
    return out;
}

ContactImportResult ContactRepository::import_csv(const std::string& csv_text, int64_t now_ms) {
    ContactImportResult res;
    std::string text = csv_text;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
    std::vector<std::string> lines;
    {
        std::stringstream ss(text);
        std::string line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) lines.push_back(line);
        }
    }
    if (lines.empty()) return res;
    std::map<std::string, int> col;
    {
        const auto head = parse_csv_line(lines[0]);
        for (size_t i = 0; i < head.size(); ++i) {
            const std::string h = rules::trim(head[i]);
            if (h == "姓名" || h == "name") col["name"] = static_cast<int>(i);
            else if (h == "号码" || h == "手机" || h == "number" || h == "phone") col["number"] = static_cast<int>(i);
            else if (h == "类型" || h == "type") col["type"] = static_cast<int>(i);
            else if (h == "公司" || h == "company") col["company"] = static_cast<int>(i);
            else if (h == "分机" || h == "ext" || h == "ext") col["ext"] = static_cast<int>(i);
            else if (h == "技能组" || h == "group") col["group"] = static_cast<int>(i);
            else if (h == "备注" || h == "note") col["note"] = static_cast<int>(i);
            else if (h == "标签" || h == "tags") col["tags"] = static_cast<int>(i);
            else if (h == "可接AI转人工" || h == "ai_handover") col["ai_handover"] = static_cast<int>(i);
            else if (h == "AI白名单" || h == "ai_whitelist") col["ai_whitelist"] = static_cast<int>(i);
        }
        if (!col.count("name")) {
            res.failed = 1;
            res.errors.push_back("表头缺少「姓名」列");
            return res;
        }
    }
    auto cell = [&col](const std::vector<std::string>& f, const char* key) -> std::string {
        auto it = col.find(key);
        if (it == col.end() || it->second < 0 || static_cast<size_t>(it->second) >= f.size()) {
            return std::string();
        }
        return strip_formula_prefix(rules::trim(f[static_cast<size_t>(it->second)]));
    };
    for (size_t i = 1; i < lines.size(); ++i) {
        const auto f = parse_csv_line(lines[i]);
        Contact c;
        c.name = cell(f, "name");
        c.number = digits_only(cell(f, "number"));
        c.type = normalize_type(cell(f, "type"));
        c.company = cell(f, "company");
        c.ext = cell(f, "ext");
        c.group_name = cell(f, "group");
        c.note = cell(f, "note");
        c.ai_whitelist = cell(f, "ai_whitelist") == "1";
        c.ai_handover = c.type == "colleague" && cell(f, "ai_handover") == "1";
        c.updated_at = now_ms;
        {
            const std::string raw_tags = cell(f, "tags");
            std::stringstream ts(raw_tags);
            std::string t;
            while (std::getline(ts, t, '|')) {
                t = rules::trim(t);
                if (!t.empty()) c.tags.push_back(t);
            }
        }
        // 去重：同号码（非同事）或同分机（同事）→ 更新已有记录
        Contact existing;
        bool dup = false;
        if (c.type == "colleague" && !c.ext.empty()) {
            const auto rows = db_.query_rows(
                "SELECT id FROM contacts WHERE type='colleague' AND ext = ? LIMIT 1;",
                {SqlValue::text(c.ext)});
            if (!rows.empty()) {
                c.id = rows[0][0].as_text();
                dup = true;
            }
        } else if (!c.number.empty()) {
            if (find_by_number(c.number, existing)) {
                c.id = existing.id;
                dup = true;
            }
        }
        std::string err;
        if (!save(c, &err)) {
            ++res.failed;
            if (res.errors.size() < 20) {
                res.errors.push_back("第 " + std::to_string(i + 1) + " 行：" + err);
            }
            continue;
        }
        if (dup) ++res.updated;
        else ++res.imported;
    }
    return res;
}

}  // namespace calldesk
