#include "CredentialStore.h"

namespace App {

namespace {

constexpr char kMagic[] = { 'C', 'N', 'C', 1 };

void wipeString(std::string& text)
{
    volatile char* p = text.empty() ? nullptr : &text[0];
    for (size_t i = 0; i < text.size(); ++i)
        p[i] = 0;
    text.clear();
}

} // namespace

bool encodeCredential(const LoginMaterial& login, std::string& out)
{
    out.clear();
    if (login.userName.empty() || login.userName.size() > kMaxStoredUserName || login.authData.empty()
        || login.authData.size() > kMaxStoredCredential)
        return false;
    out.append(kMagic, sizeof(kMagic));
    out += static_cast<char>(login.userName.size() >> 8);
    out += static_cast<char>(login.userName.size());
    out += login.userName;
    for (int shift = 24; shift >= 0; shift -= 8)
        out += static_cast<char>(login.authType >> shift);
    out += static_cast<char>(login.authData.size() >> 8);
    out += static_cast<char>(login.authData.size());
    out.append(reinterpret_cast<const char*>(login.authData.data()), login.authData.size());
    return true;
}

bool decodeCredential(const std::string& text, LoginMaterial& out)
{
    out.wipe();
    auto byte = [&](size_t i) { return static_cast<uint8_t>(text[i]); };
    size_t at = sizeof(kMagic);
    if (text.size() < at + 2 || text.compare(0, sizeof(kMagic), kMagic, sizeof(kMagic)) != 0)
        return false;
    size_t nameSize = size_t(byte(at)) << 8 | byte(at + 1);
    at += 2;
    if (!nameSize || nameSize > kMaxStoredUserName || text.size() - at < nameSize + 6)
        return false;
    std::string name = text.substr(at, nameSize);
    at += nameSize;
    uint32_t type = uint32_t(byte(at)) << 24 | uint32_t(byte(at + 1)) << 16 | uint32_t(byte(at + 2)) << 8 | byte(at + 3);
    at += 4;
    size_t dataSize = size_t(byte(at)) << 8 | byte(at + 1);
    at += 2;
    if (!dataSize || dataSize > kMaxStoredCredential || text.size() - at != dataSize)
        return false;
    out.userName = name;
    out.authType = type;
    out.authData.assign(text.begin() + static_cast<std::ptrdiff_t>(at), text.end());
    return true;
}

bool CredentialStore::load(LoginMaterial& out)
{
    out.wipe();
    // With persistent login off, a file left from a run that had it on goes.
    if (!m_persist && m_storage.exists(kCredentialFile))
        m_storage.remove(kCredentialFile);
    if (!m_persist || !m_storage.exists(kCredentialFile))
        return false;
    std::string text;
    bool read = m_storage.read(kCredentialFile, text);
    bool decoded = read && decodeCredential(text, out);
    wipeString(text);
    if (!decoded)
        m_storage.wipe();
    return decoded;
}

bool CredentialStore::save(const LoginMaterial& login)
{
    if (!m_persist)
        return false;
    std::string text;
    if (!encodeCredential(login, text))
        return false;
    bool written = m_storage.write(kCredentialFile, text);
    wipeString(text);
    return written;
}

// A temp file beside the credential that stays counts, since it may still hold the bytes.
bool CredentialStore::forget()
{
    bool wiped = m_storage.wipe();
    return !m_storage.exists(kCredentialFile) && wiped;
}

} // namespace App
