// SPDX-License-Identifier: GPL-3.0-or-later
// macOS Keychain 封装（Security.framework）。其他平台返回 nullptr，由 FileKeychain 回退。
#include "storage/keychain.h"

#if defined(__APPLE__)
#include <Security/Security.h>

#include <vector>
#endif

namespace calldesk {
namespace {

#if defined(__APPLE__)
class MacKeychain : public Keychain {
public:
    explicit MacKeychain(std::string service) : service_(std::move(service)) {}

    bool set(const std::string& key, const std::string& value) override {
        remove(key);
        std::vector<uint8_t> data(value.begin(), value.end());
        CFDataRef cf_data = CFDataCreate(kCFAllocatorDefault, data.data(),
                                         static_cast<CFIndex>(data.size()));
        CFStringRef cf_service = CFStringCreateWithCString(kCFAllocatorDefault, service_.c_str(),
                                                           kCFStringEncodingUTF8);
        CFStringRef cf_account = CFStringCreateWithCString(kCFAllocatorDefault, key.c_str(),
                                                           kCFStringEncodingUTF8);
        const void* keys[] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecValueData};
        const void* values[] = {kSecClassGenericPassword, cf_service, cf_account, cf_data};
        CFDictionaryRef query = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 4,
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        OSStatus status = SecItemAdd(query, nullptr);
        CFRelease(query);
        CFRelease(cf_data);
        CFRelease(cf_service);
        CFRelease(cf_account);
        return status == errSecSuccess;
    }

    bool get(const std::string& key, std::string& out) const override {
        CFStringRef cf_service = CFStringCreateWithCString(kCFAllocatorDefault, service_.c_str(),
                                                           kCFStringEncodingUTF8);
        CFStringRef cf_account = CFStringCreateWithCString(kCFAllocatorDefault, key.c_str(),
                                                           kCFStringEncodingUTF8);
        const void* keys[] = {kSecClass, kSecAttrService, kSecAttrAccount, kSecReturnData,
                              kSecMatchLimit};
        const void* values[] = {kSecClassGenericPassword, cf_service, cf_account, kCFBooleanTrue,
                                kSecMatchLimitOne};
        CFDictionaryRef query = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 5,
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        CFTypeRef result = nullptr;
        OSStatus status = SecItemCopyMatching(query, &result);
        CFRelease(query);
        CFRelease(cf_service);
        CFRelease(cf_account);
        if (status != errSecSuccess || !result) return false;
        CFDataRef data = static_cast<CFDataRef>(result);
        out.assign(reinterpret_cast<const char*>(CFDataGetBytePtr(data)),
                   static_cast<size_t>(CFDataGetLength(data)));
        CFRelease(result);
        return true;
    }

    bool remove(const std::string& key) override {
        CFStringRef cf_service = CFStringCreateWithCString(kCFAllocatorDefault, service_.c_str(),
                                                           kCFStringEncodingUTF8);
        CFStringRef cf_account = CFStringCreateWithCString(kCFAllocatorDefault, key.c_str(),
                                                           kCFStringEncodingUTF8);
        const void* keys[] = {kSecClass, kSecAttrService, kSecAttrAccount};
        const void* values[] = {kSecClassGenericPassword, cf_service, cf_account};
        CFDictionaryRef query = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 3,
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        OSStatus status = SecItemDelete(query);
        CFRelease(query);
        CFRelease(cf_service);
        CFRelease(cf_account);
        return status == errSecSuccess || status == errSecItemNotFound;
    }

    std::string backend_name() const override { return "macos-keychain"; }

private:
    std::string service_;
};
#endif

}  // namespace

std::unique_ptr<Keychain> make_system_keychain(const std::string& service_name) {
#if defined(__APPLE__)
    // 探活：能查询即视为可用（无交互授权弹窗的风险由调用方在无头/测试环境避免）
    return std::make_unique<MacKeychain>(service_name);
#else
    (void)service_name;
    return nullptr;
#endif
}

}  // namespace calldesk
