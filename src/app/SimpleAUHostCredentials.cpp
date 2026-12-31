#ifdef SAV_LIBSECRET
#include <libsecret/secret.h>
#endif
#include "app/SimpleAUHost.h"
#include <QSettings>
#ifdef Q_OS_MACOS
#include <Security/Security.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#endif

namespace sav::tune {
namespace {
// Key the credential by the normalized origin. Editing a preference must never
// cause a token issued for one machine to be sent to a different machine.
constexpr auto urlKey = "simpleAUHost/url";
constexpr auto rememberKey = "simpleAUHost/rememberToken";

#ifdef Q_OS_MACOS
CFMutableDictionaryRef keychainQuery(const QString& url) {
    auto query = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(query, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query, kSecAttrService, CFSTR("SimpleAVShow.SimpleAUHost"));
    const auto account = url.toCFString();
    CFDictionarySetValue(query, kSecAttrAccount, account);
    CFRelease(account);
    return query;
}
QByteArray loadToken(const QString& url) {
    auto query = keychainQuery(url);
    CFDictionarySetValue(query, kSecReturnData, kCFBooleanTrue);
    CFTypeRef value = nullptr;
    const auto status = SecItemCopyMatching(query, &value);
    CFRelease(query);
    if (status != errSecSuccess || !value) return {};
    const auto token = QByteArray::fromCFData(static_cast<CFDataRef>(value));
    CFRelease(value);
    return token;
}
bool storeToken(const QString& url, const QByteArray& token) {
    auto query = keychainQuery(url);
    OSStatus status;
    if (token.isEmpty()) {
        status = SecItemDelete(query);
        if (status == errSecItemNotFound) status = errSecSuccess;
    } else {
        const auto data = token.toCFData();
        auto fields = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFDictionarySetValue(fields, kSecValueData, data);
        status = SecItemUpdate(query, fields);
        if (status == errSecItemNotFound) {
            CFDictionarySetValue(query, kSecValueData, data);
            status = SecItemAdd(query, nullptr);
        }
        CFRelease(fields);
        CFRelease(data);
    }
    CFRelease(query);
    return status == errSecSuccess;
}
#elif defined(Q_OS_WIN)
std::wstring targetName(const QString& url) {
    return L"SimpleAVShow/SimpleAUHost/" + url.toStdWString();
}
QByteArray loadToken(const QString& url) {
    PCREDENTIALW item = nullptr;
    if (!CredReadW(targetName(url).c_str(), CRED_TYPE_GENERIC, 0, &item)) return {};
    QByteArray value(reinterpret_cast<const char*>(item->CredentialBlob), item->CredentialBlobSize);
    CredFree(item);
    return value;
}
bool storeToken(const QString& url, const QByteArray& token) {
    auto target = targetName(url);
    if (token.isEmpty()) return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    CREDENTIALW item{};
    item.Type = CRED_TYPE_GENERIC;
    item.TargetName = target.data();
    item.Persist = CRED_PERSIST_LOCAL_MACHINE;
    item.CredentialBlobSize = static_cast<DWORD>(token.size());
    item.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(token.constData()));
    return CredWriteW(&item, 0);
}
#elif defined(SAV_LIBSECRET)
const SecretSchema schema = [] {
    SecretSchema s{};
    s.name = "org.simpleavshow.SimpleAUHost";
    s.attributes[0] = {"origin", SECRET_SCHEMA_ATTRIBUTE_STRING};
    return s;
}();
QByteArray loadToken(const QString& url) {
    auto* password = secret_password_lookup_sync(&schema, nullptr, nullptr, "origin", url.toUtf8().constData(), nullptr);
    if (!password) return {};
    QByteArray value(password);
    secret_password_free(password);
    return value;
}
bool storeToken(const QString& url, const QByteArray& token) {
    const auto origin = url.toUtf8();
    if (!token.isEmpty())
        return secret_password_store_sync(&schema, SECRET_COLLECTION_DEFAULT, "SimpleAVShow · SimpleAUHost", token.constData(),
                                          nullptr, nullptr, "origin", origin.constData(), nullptr);
    GError* error = nullptr;
    secret_password_clear_sync(&schema, nullptr, &error, "origin", origin.constData(), nullptr);
    if (!error) return true;
    g_error_free(error);
    return false;
}
#else
QByteArray loadToken(const QString&) { return {}; }
bool storeToken(const QString&, const QByteArray&) { return false; }
#endif
}

QString credentialStoreName() {
#ifdef Q_OS_MACOS
    return "Keychain";
#elif defined(Q_OS_WIN)
    return "Credential Manager";
#elif defined(SAV_LIBSECRET)
    return "the system keyring";
#else
    return {};
#endif
}
const CredentialStore& systemCredentialStore() {
    static const CredentialStore store{loadToken, storeToken};
    return store;
}
Connection loadConnection(const CredentialStore& store) {
    QSettings settings;
    Connection connection;
    connection.url = normalizedUrl(settings.value(urlKey, localUrl).toString());
    connection.remember = settings.value(rememberKey, false).toBool();
    if (connection.remember && !connection.url.isEmpty()) connection.token = store.read(connection.url);
    return connection;
}
SaveResult saveConnection(const Connection& previous, const Connection& next, const CredentialStore& store) {
    if (const auto error = next.error(); !error.isEmpty()) return {false, error};
    if (next.remember && (next.token.isEmpty() || !store.write(next.url, next.token)))
        return {false, "Could not save the SimpleAUHost access token. Uncheck Remember to use it for this session."};
    QSettings settings;
    settings.setValue(urlKey, next.url);
    settings.setValue(rememberKey, next.remember);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return {false, "Could not save the SimpleAUHost connection settings."};
    // An unavailable keyring must not prevent switching to local or session-only use.
    // Stop looking up the old credential before attempting to remove it.
    if (previous.remember && (!next.remember || previous.url != next.url) && !previous.url.isEmpty() &&
        !store.write(previous.url, {}))
        return {true, "Connection applied. The previous SimpleAUHost token could not be deleted. Remove it from the system credential store."};
    return {true, "SimpleAUHost connection applied."};
}
}
