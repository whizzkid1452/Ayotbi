#include "NativeAccount.h"

#if JUCE_MAC
#include <Security/Security.h>
#elif JUCE_WINDOWS
#include <windows.h>
#include <wincred.h>
#endif

namespace ayotbi::collaboration {
namespace {

#if JUCE_MAC
using CFHandle = std::unique_ptr<const void, decltype(&CFRelease)>;
using CFQuery = std::unique_ptr<std::remove_pointer_t<CFMutableDictionaryRef>, decltype(&CFRelease)>;

CFQuery credentialQuery(const juce::String& origin)
{
    const CFHandle account(CFStringCreateWithCString(kCFAllocatorDefault, origin.toRawUTF8(), kCFStringEncodingUTF8), CFRelease);
    auto query = CFDictionaryCreateMutable(kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query, kSecAttrService, CFSTR("com.ayotbi.desktop.collaboration"));
    CFDictionarySetValue(query, kSecAttrAccount, account.get());
    return CFQuery(query, CFRelease);
}
#elif JUCE_WINDOWS
juce::String credentialTarget(const juce::String& origin)
{
    return "Ayotbi/Collaboration/" + origin;
}
#endif

}

juce::String readCredential(const juce::String& origin)
{
#if JUCE_MAC
    const auto query = credentialQuery(origin);
    CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);
    CFTypeRef result = nullptr;
    const auto status = SecItemCopyMatching(query.get(), &result);
    const CFHandle value(result, CFRelease);
    if (status == errSecItemNotFound) return {};
    if (status != errSecSuccess || !value || CFGetTypeID(value.get()) != CFDataGetTypeID())
        throw AccountError("credential_store_unavailable");

    const auto data = static_cast<CFDataRef>(value.get());
    const auto size = CFDataGetLength(data);
    return size == 43 ? juce::String::fromUTF8(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), 43) : juce::String();
#elif JUCE_WINDOWS
    const auto target = credentialTarget(origin);
    PCREDENTIALW result = nullptr;
    if (!CredReadW(target.toWideCharPointer(), CRED_TYPE_GENERIC, 0, &result)) {
        if (GetLastError() == ERROR_NOT_FOUND) return {};
        throw AccountError("credential_store_unavailable");
    }

    const std::unique_ptr<CREDENTIALW, decltype(&CredFree)> value(result, CredFree);
    return value->CredentialBlobSize == 43
        ? juce::String::fromUTF8(reinterpret_cast<const char*>(value->CredentialBlob), 43) : juce::String();
#endif
}

void writeCredential(const juce::String& origin, const juce::String& token)
{
#if JUCE_MAC
    const auto query = credentialQuery(origin);
    const CFHandle secret(CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(token.toRawUTF8()),
        static_cast<CFIndex>(token.getNumBytesAsUTF8())), CFRelease);
    const void* attribute = kSecValueData;
    const void* value = secret.get();
    const CFHandle update(CFDictionaryCreate(kCFAllocatorDefault, &attribute, &value, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks), CFRelease);
    auto status = SecItemUpdate(query.get(), static_cast<CFDictionaryRef>(update.get()));
    if (status == errSecItemNotFound) {
        CFDictionarySetValue(query.get(), kSecValueData, secret.get());
        status = SecItemAdd(query.get(), nullptr);
    }
    if (status != errSecSuccess)
        throw AccountError("credential_store_unavailable");
#elif JUCE_WINDOWS
    const auto name = credentialTarget(origin);
    std::wstring target(name.toWideCharPointer());
    const auto bytes = token.toStdString();
    CREDENTIALW credential {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = target.data();
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(bytes.data()));
    credential.CredentialBlobSize = static_cast<DWORD>(bytes.size());
    if (!CredWriteW(&credential, 0))
        throw AccountError("credential_store_unavailable");
#endif
}

void eraseCredential(const juce::String& origin)
{
#if JUCE_MAC
    const auto query = credentialQuery(origin);
    const auto status = SecItemDelete(query.get());
    if (status != errSecSuccess && status != errSecItemNotFound)
        throw AccountError("credential_store_unavailable");
#elif JUCE_WINDOWS
    const auto target = credentialTarget(origin);
    if (!CredDeleteW(target.toWideCharPointer(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
        throw AccountError("credential_store_unavailable");
#endif
}

}
