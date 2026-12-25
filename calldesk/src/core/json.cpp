// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/json.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace calldesk {
namespace {

void escape_string(const std::string& s, std::string& out) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

void dump_number(const Json& j, std::string& out) {
    if (j.is_int()) {
        out += std::to_string(j.as_int());
        return;
    }
    double v = j.as_number();
    if (!std::isfinite(v)) {  // JSON 不允许 NaN/Infinity
        out += "null";
        return;
    }
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.15g", v);
    std::string s(buf);
    if (s.find_first_of(".eE") == std::string::npos) s += ".0";
    out += s;
}

struct Parser {
    const std::string& text;
    size_t pos = 0;
    std::string error;

    explicit Parser(const std::string& t) : text(t) {}

    void skip_ws() {
        while (pos < text.size()) {
            char c = text[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos;
            } else {
                break;
            }
        }
    }

    bool fail(const std::string& msg) {
        if (error.empty()) error = msg + " at offset " + std::to_string(pos);
        return false;
    }

    bool parse_value(Json& out, int depth) {
        if (depth > 64) return fail("nesting too deep");
        skip_ws();
        if (pos >= text.size()) return fail("unexpected end");
        char c = text[pos];
        if (c == '{') return parse_object(out, depth);
        if (c == '[') return parse_array(out, depth);
        if (c == '"') {
            std::string s;
            if (!parse_string(s)) return false;
            out = Json(std::move(s));
            return true;
        }
        if (c == 't' && text.compare(pos, 4, "true") == 0) {
            pos += 4;
            out = Json(true);
            return true;
        }
        if (c == 'f' && text.compare(pos, 5, "false") == 0) {
            pos += 5;
            out = Json(false);
            return true;
        }
        if (c == 'n' && text.compare(pos, 4, "null") == 0) {
            pos += 4;
            out = Json();
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out);
        return fail("unexpected character");
    }

    bool parse_string(std::string& out) {
        if (text[pos] != '"') return fail("expected string");
        ++pos;
        out.clear();
        while (pos < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[pos++]);
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= text.size()) return fail("bad escape");
                char e = text[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 > text.size()) return fail("bad unicode escape");
                        unsigned cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = text[pos + i];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                            else return fail("bad unicode escape");
                        }
                        pos += 4;
                        // 代理对
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= text.size() &&
                            text[pos] == '\\' && text[pos + 1] == 'u') {
                            unsigned lo = 0;
                            bool ok = true;
                            for (int i = 0; i < 4; ++i) {
                                char h = text[pos + 2 + i];
                                lo <<= 4;
                                if (h >= '0' && h <= '9') lo |= static_cast<unsigned>(h - '0');
                                else if (h >= 'a' && h <= 'f') lo |= static_cast<unsigned>(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') lo |= static_cast<unsigned>(h - 'A' + 10);
                                else ok = false;
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                                pos += 6;
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: return fail("bad escape");
                }
            } else if (c < 0x20) {
                return fail("control character in string");
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        return fail("unterminated string");
    }

    static void append_utf8(std::string& out, unsigned cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parse_number(Json& out) {
        size_t start = pos;
        if (text[pos] == '-') ++pos;
        if (pos >= text.size()) return fail("bad number");
        if (text[pos] == '0') {
            ++pos;
        } else if (text[pos] >= '1' && text[pos] <= '9') {
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        } else {
            return fail("bad number");
        }
        bool is_float = false;
        if (pos < text.size() && text[pos] == '.') {
            is_float = true;
            ++pos;
            if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return fail("bad number");
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        }
        if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
            is_float = true;
            ++pos;
            if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) ++pos;
            if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return fail("bad number");
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') ++pos;
        }
        std::string token = text.substr(start, pos - start);
        if (!is_float) {
            errno = 0;
            char* end = nullptr;
            long long v = std::strtoll(token.c_str(), &end, 10);
            if (errno == 0 && end && *end == '\0') {
                out = Json(static_cast<int64_t>(v));
                return true;
            }
        }
        char* end = nullptr;
        double d = std::strtod(token.c_str(), &end);
        if (!end || *end != '\0') return fail("bad number");
        out = Json(d);
        return true;
    }

    bool parse_array(Json& out, int depth) {
        ++pos;  // [
        out = Json::array();
        skip_ws();
        if (pos < text.size() && text[pos] == ']') {
            ++pos;
            return true;
        }
        while (true) {
            Json item;
            if (!parse_value(item, depth + 1)) return false;
            out.push_back(std::move(item));
            skip_ws();
            if (pos >= text.size()) return fail("unterminated array");
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == ']') {
                ++pos;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool parse_object(Json& out, int depth) {
        ++pos;  // {
        out = Json::object();
        skip_ws();
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            return true;
        }
        while (true) {
            skip_ws();
            if (pos >= text.size() || text[pos] != '"') return fail("expected object key");
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (pos >= text.size() || text[pos] != ':') return fail("expected ':'");
            ++pos;
            Json value;
            if (!parse_value(value, depth + 1)) return false;
            out[key] = std::move(value);
            skip_ws();
            if (pos >= text.size()) return fail("unterminated object");
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == '}') {
                ++pos;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }
};

}  // namespace

Json Json::array() {
    Json j;
    j.type_ = Type::Array;
    return j;
}

Json Json::object() {
    Json j;
    j.type_ = Type::Object;
    return j;
}

int64_t Json::as_int(int64_t def) const {
    if (type_ == Type::Int) return int_;
    if (type_ == Type::Double) return static_cast<int64_t>(double_);
    return def;
}

double Json::as_number(double def) const {
    if (type_ == Type::Int) return static_cast<double>(int_);
    if (type_ == Type::Double) return double_;
    return def;
}

void Json::push_back(Json v) {
    if (type_ != Type::Array) {
        type_ = Type::Array;
        array_.clear();
    }
    array_.push_back(std::move(v));
}

const Json* Json::find(const std::string& key) const {
    if (type_ != Type::Object) return nullptr;
    auto it = object_.find(key);
    return it == object_.end() ? nullptr : &it->second;
}

Json& Json::operator[](const std::string& key) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
        object_.clear();
    }
    return object_[key];
}

const Json& Json::at(const std::string& key) const {
    static const Json kNull;
    const Json* p = find(key);
    return p ? *p : kNull;
}

void Json::erase(const std::string& key) {
    if (type_ == Type::Object) object_.erase(key);
}

size_t Json::size() const {
    if (type_ == Type::Array) return array_.size();
    if (type_ == Type::Object) return object_.size();
    return 0;
}

void Json::dump_to(std::string& out, int indent, int depth) const {
    switch (type_) {
        case Type::Null: out += "null"; return;
        case Type::Bool: out += bool_ ? "true" : "false"; return;
        case Type::Int:
        case Type::Double: dump_number(*this, out); return;
        case Type::String: escape_string(string_, out); return;
        case Type::Array: {
            out.push_back('[');
            bool first = true;
            for (const auto& item : array_) {
                if (!first) out.push_back(',');
                first = false;
                if (indent >= 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>((depth + 1) * indent), ' ');
                }
                item.dump_to(out, indent, depth + 1);
            }
            if (indent >= 0 && !array_.empty()) {
                out.push_back('\n');
                out.append(static_cast<size_t>(depth * indent), ' ');
            }
            out.push_back(']');
            return;
        }
        case Type::Object: {
            out.push_back('{');
            bool first = true;
            for (const auto& kv : object_) {
                if (!first) out.push_back(',');
                first = false;
                if (indent >= 0) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>((depth + 1) * indent), ' ');
                }
                escape_string(kv.first, out);
                out.push_back(':');
                if (indent >= 0) out.push_back(' ');
                kv.second.dump_to(out, indent, depth + 1);
            }
            if (indent >= 0 && !object_.empty()) {
                out.push_back('\n');
                out.append(static_cast<size_t>(depth * indent), ' ');
            }
            out.push_back('}');
            return;
        }
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    dump_to(out, indent, 0);
    return out;
}

bool Json::parse(const std::string& text, Json& out, std::string* error) {
    Parser p(text);
    Json value;
    if (!p.parse_value(value, 0)) {
        if (error) *error = p.error;
        return false;
    }
    p.skip_ws();
    if (p.pos != text.size()) {
        if (error) *error = "trailing characters at offset " + std::to_string(p.pos);
        return false;
    }
    out = std::move(value);
    return true;
}

bool Json::operator==(const Json& other) const {
    if (type_ != other.type_) {
        if (is_number() && other.is_number()) return as_number() == other.as_number();
        return false;
    }
    switch (type_) {
        case Type::Null: return true;
        case Type::Bool: return bool_ == other.bool_;
        case Type::Int: return int_ == other.int_;
        case Type::Double: return double_ == other.double_;
        case Type::String: return string_ == other.string_;
        case Type::Array: return array_ == other.array_;
        case Type::Object: return object_ == other.object_;
    }
    return false;
}

}  // namespace calldesk
