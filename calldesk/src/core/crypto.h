// SPDX-License-Identifier: GPL-3.0-or-later
// 自研最小密码学工具：SHA-256、十六进制、Base64、随机 UUIDv4（不依赖 OpenSSL）
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace calldesk {

std::string sha256_hex(const std::string& data);
std::string sha256_hex(const uint8_t* data, size_t len);
std::vector<uint8_t> sha256_raw(const std::string& data);

std::string hex_encode(const std::vector<uint8_t>& bytes);
std::vector<uint8_t> hex_decode(const std::string& hex, bool* ok = nullptr);

std::string base64_encode(const std::string& data);
std::string base64_decode(const std::string& text);

std::vector<uint8_t> random_bytes(size_t n);
std::string uuid_v4();

// 内部通话 ID（c-xxxxxxxx）→ 平台可接受的稳定 UUID 字符串：
// 已是 UUID 形式则原样（小写）；否则由 SHA-256 派生 v4 形式（同一输入恒定）。
// 用于 X-SIP-Call-UUID 与遥测 call.record.call_id，保证两者严格一致。
std::string stable_call_uuid(const std::string& internal_call_id);

}  // namespace calldesk
