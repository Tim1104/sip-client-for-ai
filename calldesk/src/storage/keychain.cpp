// SPDX-License-Identifier: GPL-3.0-or-later
#include "storage/keychain.h"

#include <sys/stat.h>

#include <fstream>
#include <sstream>

#include "core/crypto.h"
#include "core/json.h"
#include "core/paths.h"

namespace calldesk {
namespace {

std::string xor_stream(const std::string& data, const std::string& passphrase) {
    std::string out = data;
    size_t offset = 0;
    size_t counter = 0;
    while (offset < out.size()) {
        const std::string block =
            sha256_hex(passphrase + "|" + std::to_string(counter++));
        auto bytes = hex_decode(block);
        for (size_t i = 0; i < bytes.size() && offset < out.size(); ++i, ++offset) {
            out[offset] = static_cast<char>(out[offset] ^ static_cast<char>(bytes[i]));
        }
    }
    return out;
}

}  // namespace

bool MemoryKeychain::set(const std::string& key, const std::string& value) {
    entries_[key] = value;
    return true;
}

bool MemoryKeychain::get(const std::string& key, std::string& out) const {
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    out = it->second;
    return true;
}

bool MemoryKeychain::remove(const std::string& key) {
    return entries_.erase(key) > 0;
}

FileKeychain::FileKeychain(std::string path, std::string passphrase)
    : path_(std::move(path)), passphrase_(std::move(passphrase)) {}

std::string FileKeychain::encrypt(const std::string& plain) const {
    return base64_encode(xor_stream(plain, passphrase_));
}

std::string FileKeychain::decrypt(const std::string& encoded) const {
    return xor_stream(base64_decode(encoded), passphrase_);
}

bool FileKeychain::load() const {
    if (loaded_) return true;
    loaded_ = true;
    entries_.clear();
    std::ifstream in(path_);
    if (!in) return true;  // 尚未创建视为空
    std::stringstream ss;
    ss << in.rdbuf();
    Json root;
    if (!Json::parse(ss.str(), root) || !root.is_object()) return false;
    for (const auto& kv : root.members()) {
        if (kv.second.is_string()) entries_[kv.first] = decrypt(kv.second.as_string());
    }
    return true;
}

bool FileKeychain::save() const {
    Json root = Json::object();
    for (const auto& kv : entries_) root[kv.first] = encrypt(kv.second);
    std::ofstream out(path_, std::ios::trunc);
    if (!out) return false;
    out << root.dump(2);
    out.close();
#ifndef _WIN32
    chmod(path_.c_str(), S_IRUSR | S_IWUSR);
#endif
    return static_cast<bool>(out);
}

bool FileKeychain::set(const std::string& key, const std::string& value) {
    load();
    entries_[key] = value;
    return save();
}

bool FileKeychain::get(const std::string& key, std::string& out) const {
    load();
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    out = it->second;
    return true;
}

bool FileKeychain::remove(const std::string& key) {
    load();
    if (entries_.erase(key) == 0) return false;
    return save();
}

std::unique_ptr<Keychain> make_keychain(bool prefer_system, const std::string& fallback_path) {
    if (prefer_system) {
        auto sys = make_system_keychain();
        if (sys) return sys;
    }
    const std::string path =
        fallback_path.empty() ? paths::keychain_fallback_path() : fallback_path;
    return std::make_unique<FileKeychain>(path);
}

std::string keychain_key_from_ref(const std::string& ref) {
    const std::string prefix = "keychain://";
    if (ref.rfind(prefix, 0) == 0) return ref.substr(prefix.size());
    return ref;
}

}  // namespace calldesk
