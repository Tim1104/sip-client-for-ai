// SPDX-License-Identifier: GPL-3.0-or-later
// 自研最小 JSON（无外部依赖，GPLv3 兼容）：解析 / 序列化 / 规范化（键有序、无空白，用于哈希去重）
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace calldesk {

class Json {
public:
    enum class Type { Null, Bool, Int, Double, String, Array, Object };
    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : type_(Type::Bool), bool_(b) {}
    Json(int v) : type_(Type::Int), int_(v) {}
    Json(int64_t v) : type_(Type::Int), int_(v) {}
    Json(uint32_t v) : type_(Type::Int), int_(static_cast<int64_t>(v)) {}
    Json(double v) : type_(Type::Double), double_(v) {}
    Json(const char* s) : type_(Type::String), string_(s ? s : "") {}
    Json(std::string s) : type_(Type::String), string_(std::move(s)) {}

    static Json array();
    static Json object();

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_bool() const { return type_ == Type::Bool; }
    bool is_number() const { return type_ == Type::Int || type_ == Type::Double; }
    bool is_int() const { return type_ == Type::Int; }
    bool is_string() const { return type_ == Type::String; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }

    bool as_bool(bool def = false) const { return type_ == Type::Bool ? bool_ : def; }
    int64_t as_int(int64_t def = 0) const;
    double as_number(double def = 0.0) const;
    const std::string& as_string() const { return string_; }
    std::string str(const std::string& def = "") const { return type_ == Type::String ? string_ : def; }

    // 数组
    const Array& items() const { return array_; }
    Array& items() { type_ = Type::Array; return array_; }
    void push_back(Json v);
    // 对象
    const Object& members() const { return object_; }
    Object& members() { type_ = Type::Object; return object_; }
    bool contains(const std::string& key) const { return type_ == Type::Object && object_.count(key) > 0; }
    const Json* find(const std::string& key) const;
    Json& operator[](const std::string& key);        // 不存在则创建 null
    const Json& at(const std::string& key) const;    // 不存在返回静态 null
    void erase(const std::string& key);
    size_t size() const;

    // indent < 0 为紧凑输出；对象键按字典序（std::map），因此也是规范化形式
    std::string dump(int indent = -1) const;
    std::string canonical() const { return dump(-1); }

    static bool parse(const std::string& text, Json& out, std::string* error = nullptr);
    bool operator==(const Json& other) const;
    bool operator!=(const Json& other) const { return !(*this == other); }

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    int64_t int_ = 0;
    double double_ = 0.0;
    std::string string_;
    Array array_;
    Object object_;

    void dump_to(std::string& out, int indent, int depth) const;
};

}  // namespace calldesk
