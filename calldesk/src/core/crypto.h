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

}  // namespace calldesk
