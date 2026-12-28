// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/ai_protocol.h"

#include <algorithm>
#include <cctype>

#include "core/crypto.h"
#include "core/format.h"
#include "core/rules/config_rules.h"

namespace calldesk::ai {

const char* const kToolTransferToHuman = "transfer_to_human";
const char* const kToolTransferToContact = "transfer_to_contact";
const char* const kToolTransferToExtension = "transfer_to_extension";
const char* const kToolHangUpCall = "hang_up_call";

namespace {

constexpr uint32_t kWireVarint = 0;
constexpr uint32_t kWire64 = 1;
constexpr uint32_t kWireLen = 2;
constexpr uint32_t kWire32 = 5;

void put_varint(std::vector<uint8_t>& out, uint64_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<uint8_t>((v & 0x7F) | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<uint8_t>(v));
}

void put_tag(std::vector<uint8_t>& out, uint32_t field, uint32_t wire) {
    put_varint(out, (static_cast<uint64_t>(field) << 3) | wire);
}

void put_varint_field(std::vector<uint8_t>& out, uint32_t field, uint64_t v) {
    if (v == 0) return;  // proto3 默认值不序列化
    put_tag(out, field, kWireVarint);
    put_varint(out, v);
}

void put_bytes_field(std::vector<uint8_t>& out, uint32_t field, const void* data, size_t len) {
    put_tag(out, field, kWireLen);
    put_varint(out, len);
    const auto* p = static_cast<const uint8_t*>(data);
    out.insert(out.end(), p, p + len);
}

void put_string_field(std::vector<uint8_t>& out, uint32_t field, const std::string& s) {
    put_bytes_field(out, field, s.data(), s.size());
}

bool read_varint(const uint8_t* data, size_t size, size_t& pos, uint64_t& out) {
    uint64_t result = 0;
    int shift = 0;
    while (pos < size && shift < 64) {
        const uint8_t b = data[pos++];
        result |= static_cast<uint64_t>(b & 0x7F) << shift;
        if ((b & 0x80) == 0) {
            out = result;
            return true;
        }
        shift += 7;
    }
    return false;
}

bool skip_field(const uint8_t* data, size_t size, size_t& pos, uint32_t wire) {
    uint64_t v = 0;
    switch (wire) {
        case kWireVarint:
            return read_varint(data, size, pos, v);
        case kWire64:
            if (size - pos < 8) return false;
            pos += 8;
            return true;
        case kWireLen: {
            uint64_t len = 0;
            if (!read_varint(data, size, pos, len)) return false;
            if (len > size - pos) return false;
            pos += static_cast<size_t>(len);
            return true;
        }
        case kWire32:
            if (size - pos < 4) return false;
            pos += 4;
            return true;
        default:
            return false;
    }
}

// 读取长度分隔字段的内容指针
bool read_len_field(const uint8_t* data, size_t size, size_t& pos, uint64_t& len) {
    if (!read_varint(data, size, pos, len)) return false;
    if (len > size - pos) return false;
    return true;
}

// 逐字段遍历子消息；handler(field, wire, ptr, len) 返回 false 表示中止
template <typename Handler>
bool iterate_fields(const uint8_t* data, size_t size, Handler handler) {
    size_t pos = 0;
    while (pos < size) {
        uint64_t tag = 0;
        if (!read_varint(data, size, pos, tag)) return false;
        const uint32_t field = static_cast<uint32_t>(tag >> 3);
        const uint32_t wire = static_cast<uint32_t>(tag & 7);
        if (field == 0) return false;
        if (wire == kWireLen) {
            uint64_t len = 0;
            if (!read_len_field(data, size, pos, len)) return false;
            const uint8_t* ptr = data + pos;
            pos += static_cast<size_t>(len);
            if (!handler(field, wire, ptr, static_cast<size_t>(len))) return false;
        } else if (wire == kWireVarint) {
            uint64_t v = 0;
            if (!read_varint(data, size, pos, v)) return false;
            if (!handler(field, wire, nullptr, static_cast<size_t>(v))) return false;
        } else {
            const size_t before = pos;
            if (!skip_field(data, size, pos, wire)) return false;
            (void)before;
            if (!handler(field, wire, nullptr, 0)) return false;
        }
    }
    return true;
}

std::string str_from(const uint8_t* ptr, size_t len) {
    return std::string(reinterpret_cast<const char*>(ptr), len);
}

}  // namespace

std::vector<uint8_t> encode_frame(const PipecatFrame& frame) {
    std::vector<uint8_t> body;
    uint32_t outer_field = 0;
    switch (frame.kind) {
        case PipecatFrame::Kind::Text:
            outer_field = 1;
            put_varint_field(body, 1, frame.id);
            if (!frame.name.empty()) put_string_field(body, 2, frame.name);
            put_string_field(body, 3, frame.text);
            break;
        case PipecatFrame::Kind::Audio:
            outer_field = 2;
            put_varint_field(body, 1, frame.id);
            if (!frame.name.empty()) put_string_field(body, 2, frame.name);
            put_bytes_field(body, 3, frame.audio.data(), frame.audio.size());
            put_varint_field(body, 4, frame.sample_rate);
            put_varint_field(body, 5, frame.num_channels);
            if (frame.has_pts) put_varint_field(body, 6, frame.pts);
            break;
        case PipecatFrame::Kind::Transcription:
            outer_field = 3;
            put_varint_field(body, 1, frame.id);
            if (!frame.name.empty()) put_string_field(body, 2, frame.name);
            put_string_field(body, 3, frame.text);
            if (!frame.user_id.empty()) put_string_field(body, 4, frame.user_id);
            if (!frame.timestamp.empty()) put_string_field(body, 5, frame.timestamp);
            break;
        case PipecatFrame::Kind::Message:
            outer_field = 4;
            put_string_field(body, 1, frame.message_data);
            break;
        case PipecatFrame::Kind::Interruption:
            outer_field = 5;
            put_varint_field(body, 1, frame.id);
            if (!frame.name.empty()) put_string_field(body, 2, frame.name);
            break;
        case PipecatFrame::Kind::Unknown:
            return {};
    }
    if (outer_field == 0) return {};
    std::vector<uint8_t> out;
    put_bytes_field(out, outer_field, body.data(), body.size());
    return out;
}

bool decode_frame(const uint8_t* data, size_t size, PipecatFrame& out) {
    if (!data || size == 0) return false;
    PipecatFrame frame;
    bool ok = iterate_fields(data, size, [&](uint32_t field, uint32_t wire, const uint8_t* ptr,
                                             size_t len) -> bool {
        if (wire != kWireLen) return true;  // 忽略未知的非消息字段
        if (field < 1 || field > 5) return true;
        switch (field) {
            case 1: frame.kind = PipecatFrame::Kind::Text; break;
            case 2: frame.kind = PipecatFrame::Kind::Audio; break;
            case 3: frame.kind = PipecatFrame::Kind::Transcription; break;
            case 4: frame.kind = PipecatFrame::Kind::Message; break;
            case 5: frame.kind = PipecatFrame::Kind::Interruption; break;
            default: return true;
        }
        return iterate_fields(ptr, len, [&](uint32_t f, uint32_t w, const uint8_t* p,
                                            size_t l) -> bool {
            if (w != kWireLen) {
                if (w != kWireVarint) return true;
                switch (frame.kind) {
                    case PipecatFrame::Kind::Text:
                    case PipecatFrame::Kind::Transcription:
                    case PipecatFrame::Kind::Interruption:
                        if (f == 1) frame.id = l;
                        break;
                    case PipecatFrame::Kind::Audio:
                        if (f == 4) frame.sample_rate = static_cast<uint32_t>(l);
                        if (f == 5) frame.num_channels = static_cast<uint32_t>(l);
                        if (f == 6) {
                            frame.pts = l;
                            frame.has_pts = true;
                        }
                        break;
                    default:
                        break;
                }
                return true;
            }
            switch (frame.kind) {
                case PipecatFrame::Kind::Text:
                    if (f == 2) frame.name = str_from(p, l);
                    if (f == 3) frame.text = str_from(p, l);
                    break;
                case PipecatFrame::Kind::Audio:
                    if (f == 2) frame.name = str_from(p, l);
                    if (f == 3) frame.audio.assign(p, p + l);
                    break;
                case PipecatFrame::Kind::Transcription:
                    if (f == 2) frame.name = str_from(p, l);
                    if (f == 3) frame.text = str_from(p, l);
                    if (f == 4) frame.user_id = str_from(p, l);
                    if (f == 5) frame.timestamp = str_from(p, l);
                    break;
                case PipecatFrame::Kind::Message:
                    if (f == 1) frame.message_data = str_from(p, l);
                    break;
                case PipecatFrame::Kind::Interruption:
                    if (f == 2) frame.name = str_from(p, l);
                    break;
                default:
                    break;
            }
            return true;
        });
    });
    if (!ok || frame.kind == PipecatFrame::Kind::Unknown) return false;
    out = std::move(frame);
    return true;
}

PipecatFrame make_message_frame(const Json& rtvi) {
    PipecatFrame f;
    f.kind = PipecatFrame::Kind::Message;
    f.message_data = rtvi.canonical();
    return f;
}

PipecatFrame make_audio_frame(const std::vector<uint8_t>& pcm, uint32_t sample_rate,
                              uint32_t channels) {
    PipecatFrame f;
    f.kind = PipecatFrame::Kind::Audio;
    f.audio = pcm;
    f.sample_rate = sample_rate;
    f.num_channels = channels;
    return f;
}

PipecatFrame make_text_frame(const std::string& text) {
    PipecatFrame f;
    f.kind = PipecatFrame::Kind::Text;
    f.text = text;
    return f;
}

PipecatFrame make_transcription_frame(const std::string& text, const std::string& user_id,
                                      const std::string& timestamp) {
    PipecatFrame f;
    f.kind = PipecatFrame::Kind::Transcription;
    f.text = text;
    f.user_id = user_id;
    f.timestamp = timestamp;
    return f;
}

PipecatFrame make_interruption_frame() {
    PipecatFrame f;
    f.kind = PipecatFrame::Kind::Interruption;
    f.name = "CancelFrame";
    return f;
}

Json make_rtvi(const std::string& type, const std::string& id, const Json& data) {
    Json j = Json::object();
    j["label"] = "rtvi-ai";
    j["type"] = type;
    if (!id.empty()) j["id"] = id;
    if (!data.is_null()) j["data"] = data;
    return j;
}

bool parse_rtvi(const Json& json, RtviMessage& out) {
    if (!json.is_object()) return false;
    if (json.at("label").str() != "rtvi-ai") return false;
    const Json* type = json.find("type");
    if (!type || !type->is_string() || type->as_string().empty()) return false;
    out.type = type->as_string();
    out.id.clear();
    if (const Json* id = json.find("id")) {
        if (id->is_string()) out.id = id->as_string();
    }
    const Json* data = json.find("data");
    out.data = data ? *data : Json();
    return true;
}

bool parse_rtvi_json(const std::string& text, RtviMessage& out) {
    Json j;
    if (!Json::parse(text, j)) return false;
    return parse_rtvi(j, out);
}

Json rtvi_client_ready() {
    Json about = Json::object();
    about["library"] = "calldesk";
    about["library_version"] = "1.0.0";
    Json data = Json::object();
    data["version"] = "1.1.0";
    data["about"] = about;
    // 服务端 RTVI Message 模型要求 id 必填；空 id 会被判为无效消息并忽略 client-ready
    return make_rtvi("client-ready", uuid_v4(), data);
}

Json rtvi_send_text(const std::string& id, const std::string& content, bool run_immediately,
                    bool audio_response) {
    Json options = Json::object();
    options["run_immediately"] = run_immediately;
    options["audio_response"] = audio_response;
    Json data = Json::object();
    data["content"] = content;
    data["options"] = options;
    return make_rtvi("send-text", id, data);
}

Json param_props(const std::vector<std::pair<std::string, std::string>>& props,
                 const std::vector<std::string>& required) {
    Json properties = Json::object();
    for (const auto& p : props) {
        Json def = Json::object();
        def["type"] = "string";
        def["description"] = p.second;
        properties[p.first] = def;
    }
    Json params = Json::object();
    params["type"] = "object";
    params["properties"] = properties;
    params["required"] = Json::array();
    for (const auto& r : required) params["required"].push_back(r);
    params["additionalProperties"] = false;
    return params;
}

Json tool_def(const std::string& name, const std::string& description, const Json& parameters) {
    Json def = Json::object();
    def["type"] = "function";
    def["name"] = name;
    def["description"] = description;
    def["parameters"] = parameters;
    return def;
}

Json rtvi_client_tools_replace(const std::string& id) {
    Json data = Json::object();
    data["t"] = "client-tools.replace";
    Json d = Json::object();
    d["tools"] = client_tool_definitions();
    data["d"] = d;
    return make_rtvi("client-message", id, data);
}

Json rtvi_tool_result(const std::string& id, const std::string& function_name,
                      const std::string& tool_call_id, const Json& result) {
    Json data = Json::object();
    data["function_name"] = function_name;
    data["tool_call_id"] = tool_call_id;
    data["result"] = result;
    return make_rtvi("llm-function-call-result", id, data);
}

Json client_tool_definitions() {
    Json tools = Json::array();
    const Json no_params = param_props({}, {});
    tools.push_back(tool_def(kToolTransferToHuman,
                             "Transfer the caller to a human agent. Call this when the caller asks "
                             "for a human, front desk or customer service.",
                             no_params));
    tools.push_back(tool_def(
        kToolTransferToContact,
        "Transfer the caller to a colleague or queue by name or extension.",
        param_props({{"contact", "Colleague name or extension number."},
                     {"reason", "Optional short reason for the transfer."}},
                    {"contact"})));
    tools.push_back(tool_def(
        kToolTransferToExtension,
        "Transfer the caller to a specific extension number.",
        param_props({{"extension", "Target extension number (3-6 digits)."},
                     {"reason", "Optional short reason for the transfer."}},
                    {"extension"})));
    tools.push_back(tool_def(kToolHangUpCall,
                             "Hang up the call after the caller has clearly said goodbye. Do not "
                             "call this for thanks or small talk.",
                             no_params));
    return tools;
}

std::string strip_ctool_prefix(const std::string& name) {
    constexpr const char* kPrefix = "ctool_";
    if (name.rfind(kPrefix, 0) == 0) return name.substr(6);
    return name;
}

bool parse_tool_call(const RtviMessage& msg, ToolCall& out) {
    if (msg.type != "llm-function-call" || !msg.data.is_object()) return false;
    const Json* fn = msg.data.find("function_name");
    const Json* call_id = msg.data.find("tool_call_id");
    if (!fn || !fn->is_string() || fn->as_string().empty()) return false;
    if (!call_id || !call_id->is_string() || call_id->as_string().empty()) return false;
    out.raw_function_name = fn->as_string();
    out.function_name = strip_ctool_prefix(out.raw_function_name);
    out.tool_call_id = call_id->as_string();
    const Json* args = msg.data.find("args");
    out.args = (args && args->is_object()) ? *args : Json::object();
    return true;
}

namespace {

std::string url_encode(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string url_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hex_val(s[i + 1]);
            const int lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i] == '+' ? ' ' : s[i]);
    }
    return out;
}

}  // namespace

bool build_ai_url(const std::string& base, const std::string& agent_id, int sample_rate_to_server,
                  int sample_rate_from_server, const std::string& room_number,
                  std::string& out_url, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    const std::string endpoint = rules::trim(base);
    const rules::Validation v = rules::validate_ai_endpoint(endpoint);
    if (!v.ok) return fail(v.message);
    const std::string agent = rules::normalize_uuid(agent_id);
    if (!rules::is_uuid(agent)) return fail("Agent ID 格式不正确，请填写 UUID");
    if (sample_rate_to_server <= 0) sample_rate_to_server = 16000;
    if (sample_rate_from_server <= 0) sample_rate_from_server = 8000;

    std::string path = endpoint;
    std::vector<std::pair<std::string, std::string>> params;
    const size_t q = endpoint.find('?');
    if (q != std::string::npos) {
        path = endpoint.substr(0, q);
        const std::string query = endpoint.substr(q + 1);
        size_t start = 0;
        while (start <= query.size()) {
            const size_t amp = query.find('&', start);
            const std::string part =
                amp == std::string::npos ? query.substr(start) : query.substr(start, amp - start);
            if (!part.empty()) {
                const size_t eq = part.find('=');
                if (eq == std::string::npos) {
                    params.emplace_back(url_decode(part), "");
                } else {
                    params.emplace_back(url_decode(part.substr(0, eq)),
                                        url_decode(part.substr(eq + 1)));
                }
            }
            if (amp == std::string::npos) break;
            start = amp + 1;
        }
    }
    // 客户端参数覆盖同名键
    auto set_param = [&](const std::string& key, const std::string& value) {
        bool found = false;
        for (auto& kv : params) {
            if (kv.first == key) {
                kv.second = value;
                found = true;
            }
        }
        if (!found) params.emplace_back(key, value);
    };
    set_param("agent_id", agent);
    set_param("enable_rtvi", "true");
    set_param("sample_rate_to_server", std::to_string(sample_rate_to_server));
    set_param("sample_rate_from_server", std::to_string(sample_rate_from_server));
    const std::string room = rules::trim(room_number);
    if (!room.empty()) {
        set_param("room_number", room);
    } else {
        params.erase(std::remove_if(params.begin(), params.end(),
                                    [](const std::pair<std::string, std::string>& kv) {
                                        return kv.first == "room_number";
                                    }),
                     params.end());
    }

    out_url = path;
    for (size_t i = 0; i < params.size(); ++i) {
        out_url += (i == 0 ? "?" : "&");
        out_url += url_encode(params[i].first);
        out_url += "=";
        out_url += url_encode(params[i].second);
    }
    return true;
}

std::map<std::string, std::string> ai_headers(const std::string& api_key,
                                              const std::string& call_id,
                                              const std::string& caller_number) {
    std::map<std::string, std::string> h;
    if (api_key.empty()) return h;
    h["Authorization"] = "Bearer " + api_key;
    if (!call_id.empty()) h["X-SIP-Call-UUID"] = call_id;
    // 仅纯数字号码才带 X-SIP-Caller
    bool digits_only = !caller_number.empty();
    for (char c : caller_number) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            digits_only = false;
            break;
        }
    }
    if (digits_only) h["X-SIP-Caller"] = caller_number;
    return h;
}

std::string room_number_for_caller(const std::string& caller_number) {
    const CallerIdent ident = parse_caller_ident(caller_number);
    // room_number = 来电号码本身（提交给 AI / MCP），无 3–6 位限制；
    // 仅匿名/无法解析为合法号码（Unknown）时不传。
    if (ident.kind == CallerKind::Unknown || ident.number.empty()) return "";
    return ident.number;
}

}  // namespace calldesk::ai
