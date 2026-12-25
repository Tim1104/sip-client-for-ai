// SPDX-License-Identifier: GPL-3.0-or-later
// SQLite 封装（全部参数化绑定）与迁移框架（PRAGMA user_version）
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct sqlite3;

namespace calldesk {

class SqlValue {
public:
    enum class Type { Null, Int, Double, Text };
    SqlValue() = default;
    static SqlValue null();
    static SqlValue integer(int64_t v);
    static SqlValue real(double v);
    static SqlValue text(std::string v);
    static SqlValue boolean(bool v) { return integer(v ? 1 : 0); }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    int64_t as_int(int64_t def = 0) const;
    double as_double(double def = 0.0) const;
    std::string as_text(const std::string& def = "") const;
    bool as_bool(bool def = false) const;

private:
    Type type_ = Type::Null;
    int64_t int_ = 0;
    double double_ = 0.0;
    std::string text_;
};

using SqlParams = std::vector<SqlValue>;
using SqlRow = std::vector<SqlValue>;

class Database {
public:
    Database();
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::string& path, std::string* error = nullptr);
    void close();
    bool is_open() const { return db_ != nullptr; }

    bool exec(const std::string& sql, const SqlParams& params = {},
              std::string* error = nullptr);
    bool query(const std::string& sql, const SqlParams& params,
               const std::function<void(const SqlRow&)>& on_row,
               std::string* error = nullptr);
    std::vector<SqlRow> query_rows(const std::string& sql, const SqlParams& params = {},
                                   std::string* error = nullptr);
    // 便捷：查询单个整数值（如 COUNT(*)）
    int64_t query_int(const std::string& sql, const SqlParams& params = {},
                      int64_t def = 0);
    int last_insert_rowid() const;
    int changes() const;

    bool begin(std::string* error = nullptr);
    bool commit(std::string* error = nullptr);
    bool rollback();

    bool migrate(std::string* error = nullptr);
    int schema_version();

    sqlite3* raw() const { return db_; }

private:
    sqlite3* db_ = nullptr;
};

}  // namespace calldesk
