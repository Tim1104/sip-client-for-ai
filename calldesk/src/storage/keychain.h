// SPDX-License-Identifier: GPL-3.0-or-later
// 凭证封装接口：系统钥匙串（macOS Keychain / Windows DPAPI / Linux libsecret）、
// 加密文件回退与内存 Mock。业务层只依赖本接口，明文凭证永不出现在设置/日志里。
#pragma once

#include <map>
#include <memory>
#include <string>

namespace calldesk {

class Keychain {
public:
    virtual ~Keychain() = default;
    virtual bool set(const std::string& key, const std::string& value) = 0;
    virtual bool get(const std::string& key, std::string& out) const = 0;
    virtual bool remove(const std::string& key) = 0;
    virtual std::string backend_name() const = 0;

    bool has(const std::string& key) const {
        std::string tmp;
        return get(key, tmp);
    }
};

// 内存 Mock（单测 / 演示模式）
class MemoryKeychain : public Keychain {
public:
    bool set(const std::string& key, const std::string& value) override;
    bool get(const std::string& key, std::string& out) const override;
    bool remove(const std::string& key) override;
    std::string backend_name() const override { return "memory"; }

private:
    std::map<std::string, std::string> entries_;
};

// 文件加密回退：无系统钥匙串时的兜底。值以 SHA-256 密钥流异或后 Base64 存盘（0600 权限）。
// 说明：这是回退方案，不等同于系统钥匙串的安全边界（PRD 3.1 要求的 fallback）。
class FileKeychain : public Keychain {
public:
    explicit FileKeychain(std::string path, std::string passphrase = "calldesk-local-fallback");
    bool set(const std::string& key, const std::string& value) override;
    bool get(const std::string& key, std::string& out) const override;
    bool remove(const std::string& key) override;
    std::string backend_name() const override { return "file-encrypted"; }

private:
    bool load() const;
    bool save() const;
    std::string encrypt(const std::string& plain) const;
    std::string decrypt(const std::string& encoded) const;

    std::string path_;
    std::string passphrase_;
    mutable std::map<std::string, std::string> entries_;
    mutable bool loaded_ = false;
};

// 系统钥匙串：当前返回 macOS Keychain（Security.framework）；其他平台返回 nullptr（由工厂回退文件）。
std::unique_ptr<Keychain> make_system_keychain(const std::string& service_name = "CallDesk AI");

// 工厂：优先系统钥匙串，失败/不可用回退 FileKeychain
std::unique_ptr<Keychain> make_keychain(bool prefer_system,
                                        const std::string& fallback_path = "");

// "keychain://ai.api_key" → "ai.api_key"
std::string keychain_key_from_ref(const std::string& ref);

}  // namespace calldesk
