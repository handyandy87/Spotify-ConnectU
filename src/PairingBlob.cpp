#include "PairingBlob.h"

#include "Aes.h"
#include "Base64.h"
#include "Sha1.h"

#include <cstring>

namespace App {

namespace {

void wipeBytes(std::vector<uint8_t>& bytes)
{
    volatile uint8_t* data = bytes.data();
    for (size_t i = 0; i < bytes.size(); ++i)
        data[i] = 0;
    bytes.clear();
}

class Reader {
public:
    Reader(const uint8_t* data, size_t size)
        : m_data(data)
        , m_size(size)
    {
    }

    bool byte(uint8_t& out)
    {
        if (m_at >= m_size)
            return false;
        out = m_data[m_at++];
        return true;
    }
    // One byte, or two when the first has its top bit set: the low seven bits, then the next
    // byte's eight above them.
    bool varint(uint32_t& out)
    {
        uint8_t low;
        if (!byte(low))
            return false;
        if (!(low & 0x80)) {
            out = low;
            return true;
        }
        uint8_t high;
        if (!byte(high))
            return false;
        out = (low & 0x7fu) | uint32_t(high) << 7;
        return true;
    }
    bool bytes(std::vector<uint8_t>* out)
    {
        uint32_t length;
        if (!varint(length) || length > m_size - m_at)
            return false;
        if (out)
            out->assign(m_data + m_at, m_data + m_at + length);
        m_at += length;
        return true;
    }

private:
    const uint8_t* m_data;
    size_t m_size;
    size_t m_at { 0 };
};

} // namespace

void LoginMaterial::wipe()
{
    wipeBytes(authData);
    userName.clear();
    authType = 0;
}

const char* blobErrorName(BlobError error)
{
    switch (error) {
    case BlobError::None: return "none";
    case BlobError::Encoding: return "encoding";
    case BlobError::Key: return "key";
    case BlobError::Short: return "short";
    case BlobError::Mac: return "mac";
    case BlobError::Login: return "login";
    }
    return "?";
}

BlobError openOuterBlob(const std::vector<uint8_t>& sharedSecret, const std::vector<uint8_t>& blob, std::vector<uint8_t>& out)
{
    out.clear();
    if (blob.size() < 16 + 20)
        return BlobError::Short;
    auto base = Sha1::digest(sharedSecret.data(), sharedSecret.size());
    auto checksumKey = HmacSha1::mac(base.data(), 16, reinterpret_cast<const uint8_t*>("checksum"), 8);
    auto encryptionKey = HmacSha1::mac(base.data(), 16, reinterpret_cast<const uint8_t*>("encryption"), 10);
    const uint8_t* iv = blob.data();
    const uint8_t* cipher = blob.data() + 16;
    size_t cipherSize = blob.size() - 16 - 20;
    auto mac = HmacSha1::mac(checksumKey.data(), checksumKey.size(), cipher, cipherSize);
    bool matches = equalConstantTime(mac.data(), blob.data() + blob.size() - 20, 20);
    if (matches) {
        out.assign(cipher, cipher + cipherSize);
        Aes aes(encryptionKey.data(), 16);
        aesCtr(aes, iv, out.data(), out.size());
    }
    volatile uint8_t* wipe = encryptionKey.data();
    for (size_t i = 0; i < encryptionKey.size(); ++i)
        wipe[i] = 0;
    return matches ? BlobError::None : BlobError::Mac;
}

BlobError openLoginBlob(const std::string& deviceId, const std::string& userName, const std::vector<uint8_t>& text,
    LoginMaterial& out)
{
    out.wipe();
    std::vector<uint8_t> data;
    if (!base64Decode(std::string(text.begin(), text.end()), data))
        return BlobError::Login;
    if (data.size() < 16 || data.size() % 16) {
        wipeBytes(data);
        return BlobError::Login;
    }

    auto secret = Sha1::digest(reinterpret_cast<const uint8_t*>(deviceId.data()), deviceId.size());
    uint8_t key[24];
    pbkdf2Sha1(secret.data(), secret.size(), reinterpret_cast<const uint8_t*>(userName.data()), userName.size(), 256, key, 20);
    auto hashed = Sha1::digest(key, 20);
    memcpy(key, hashed.data(), 20);
    key[20] = 0;
    key[21] = 0;
    key[22] = 0;
    key[23] = 20;
    {
        Aes aes(key, sizeof(key));
        for (size_t at = 0; at < data.size(); at += 16)
            aes.decryptBlock(data.data() + at, data.data() + at);
    }
    volatile uint8_t* wipe = key;
    for (size_t i = 0; i < sizeof(key); ++i)
        wipe[i] = 0;
    for (size_t i = data.size(); i-- > 16;)
        data[i] ^= data[i - 16];

    Reader reader(data.data(), data.size());
    uint8_t skip;
    uint32_t type;
    std::vector<uint8_t> auth;
    bool ok = reader.byte(skip) && reader.bytes(nullptr) && reader.byte(skip) && reader.varint(type) && reader.byte(skip)
        && reader.bytes(&auth) && !auth.empty();
    wipeBytes(data);
    if (!ok) {
        wipeBytes(auth);
        return BlobError::Login;
    }
    out.userName = userName;
    out.authType = type;
    out.authData = std::move(auth);
    return BlobError::None;
}

BlobError openAddUserBlob(const DiffieHellman& dh, const std::string& deviceId, const std::string& userName,
    const std::string& blob, const std::string& clientKey, LoginMaterial& out)
{
    out.wipe();
    std::vector<uint8_t> outer;
    std::vector<uint8_t> remote;
    if (!base64Decode(blob, outer) || !base64Decode(clientKey, remote))
        return BlobError::Encoding;
    std::vector<uint8_t> secret;
    if (!dh.sharedSecret(remote.data(), remote.size(), secret))
        return BlobError::Key;
    std::vector<uint8_t> text;
    BlobError error = openOuterBlob(secret, outer, text);
    wipeBytes(secret);
    if (error == BlobError::None)
        error = openLoginBlob(deviceId, userName, text, out);
    wipeBytes(text);
    return error;
}

} // namespace App
