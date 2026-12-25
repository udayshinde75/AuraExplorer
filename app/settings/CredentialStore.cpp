#include "aura/settings/CredentialStore.h"

// No Qt here: GLib uses identifiers that Qt defines as macros.

#if defined(__APPLE__)

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <memory>
#include <type_traits>

namespace aura::credentials {

namespace {

struct Release {
    void operator()(CFTypeRef ref) const {
        if (ref != nullptr) CFRelease(ref);
    }
};
template <typename Ref>
using Owned = std::unique_ptr<std::remove_pointer_t<Ref>, Release>;

Owned<CFStringRef> text(const std::string& value) {
    return Owned<CFStringRef>(
        CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(value.data()),
                                static_cast<CFIndex>(value.size()), kCFStringEncodingUTF8, 0));
}

Owned<CFMutableDictionaryRef> item(const std::string& account) {
    Owned<CFMutableDictionaryRef> query(CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    CFDictionarySetValue(query.get(), kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query.get(), kSecAttrService, CFSTR("AURA"));
    CFDictionarySetValue(query.get(), kSecAttrAccount, text(account).get());
    return query;
}

}  // namespace

bool available() {
    return true;
}

std::optional<std::string> load(const std::string& account) {
    const auto query = item(account);
    CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef result = nullptr;
    if (SecItemCopyMatching(query.get(), &result) != errSecSuccess) return std::nullopt;
    const Owned<CFDataRef> data(static_cast<CFDataRef>(result));
    return std::string(reinterpret_cast<const char*>(CFDataGetBytePtr(data.get())),
                       static_cast<size_t>(CFDataGetLength(data.get())));
}

bool save(const std::string& account, const std::string& secret) {
    const Owned<CFDataRef> data(CFDataCreate(kCFAllocatorDefault,
                                             reinterpret_cast<const UInt8*>(secret.data()),
                                             static_cast<CFIndex>(secret.size())));
    const Owned<CFMutableDictionaryRef> change(CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    CFDictionarySetValue(change.get(), kSecValueData, data.get());
    const auto query = item(account);
    OSStatus status = SecItemUpdate(query.get(), change.get());
    if (status == errSecItemNotFound) {
        CFDictionarySetValue(query.get(), kSecValueData, data.get());
        CFDictionarySetValue(query.get(), kSecAttrAccessible, kSecAttrAccessibleWhenUnlockedThisDeviceOnly);
        status = SecItemAdd(query.get(), nullptr);
    }
    return status == errSecSuccess;
}

bool remove(const std::string& account) {
    const OSStatus status = SecItemDelete(item(account).get());
    return status == errSecSuccess || status == errSecItemNotFound;
}

}  // namespace aura::credentials

#elif defined(AURA_HAVE_LIBSECRET)

#include <libsecret/secret.h>

namespace aura::credentials {

namespace {

const SecretSchema* schema() {
    static const SecretSchema value = {"org.aura.Browser",
                                       SECRET_SCHEMA_NONE,
                                       {{"account", SECRET_SCHEMA_ATTRIBUTE_STRING}, {nullptr, {}}},
                                       0,
                                       {},
                                       {},
                                       {},
                                       {},
                                       {},
                                       {},
                                       {}};
    return &value;
}

/// True if the call reported no error. Frees the error.
bool succeeded(GError* error) {
    if (error == nullptr) return true;
    g_error_free(error);
    return false;
}

}  // namespace

bool available() {
    GError* error = nullptr;
    SecretService* service = secret_service_get_sync(SECRET_SERVICE_NONE, nullptr, &error);
    if (service != nullptr) g_object_unref(service);
    return succeeded(error) && service != nullptr;
}

std::optional<std::string> load(const std::string& account) {
    GError* error = nullptr;
    gchar* value =
        secret_password_lookup_sync(schema(), nullptr, &error, "account", account.c_str(), nullptr);
    if (!succeeded(error) || value == nullptr) return std::nullopt;
    std::string result(value);
    secret_password_free(value);
    return result;
}

bool save(const std::string& account, const std::string& secret) {
    GError* error = nullptr;
    const gboolean stored =
        secret_password_store_sync(schema(), SECRET_COLLECTION_DEFAULT, "AURA", secret.c_str(), nullptr,
                                   &error, "account", account.c_str(), nullptr);
    return succeeded(error) && stored != FALSE;
}

bool remove(const std::string& account) {
    GError* error = nullptr;
    secret_password_clear_sync(schema(), nullptr, &error, "account", account.c_str(), nullptr);
    return succeeded(error);
}

}  // namespace aura::credentials

#else

namespace aura::credentials {

bool available() {
    return false;
}
std::optional<std::string> load(const std::string&) {
    return std::nullopt;
}
bool save(const std::string&, const std::string&) {
    return false;
}
bool remove(const std::string&) {
    return false;
}

}  // namespace aura::credentials

#endif
