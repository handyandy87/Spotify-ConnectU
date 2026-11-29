#include "Sha1.h"

#include <cstring>

namespace App {

namespace {

uint32_t rotl(uint32_t value, int bits)
{
    return (value << bits) | (value >> (32 - bits));
}

} // namespace

Sha1::Sha1()
    : m_state { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 }
{
}

void Sha1::block(const uint8_t* data)
{
    uint32_t w[80];
    for (int i = 0; i < 16; ++i)
        w[i] = uint32_t(data[i * 4]) << 24 | uint32_t(data[i * 4 + 1]) << 16 | uint32_t(data[i * 4 + 2]) << 8 | data[i * 4 + 3];
    for (int i = 16; i < 80; ++i)
        w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = m_state[0], b = m_state[1], c = m_state[2], d = m_state[3], e = m_state[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        uint32_t t = rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl(b, 30);
        b = a;
        a = t;
    }
    m_state[0] += a;
    m_state[1] += b;
    m_state[2] += c;
    m_state[3] += d;
    m_state[4] += e;
}

void Sha1::update(const uint8_t* data, size_t size)
{
    m_bytes += size;
    while (size) {
        size_t take = 64 - m_buffered < size ? 64 - m_buffered : size;
        memcpy(m_buffer + m_buffered, data, take);
        m_buffered += take;
        data += take;
        size -= take;
        if (m_buffered == 64) {
            block(m_buffer);
            m_buffered = 0;
        }
    }
}

Sha1Digest Sha1::finish()
{
    uint64_t bits = m_bytes * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    pad = 0;
    while (m_buffered != 56)
        update(&pad, 1);
    uint8_t length[8];
    for (int i = 0; i < 8; ++i)
        length[i] = static_cast<uint8_t>(bits >> (56 - i * 8));
    update(length, 8);
    Sha1Digest out;
    for (int i = 0; i < 5; ++i) {
        out[i * 4] = static_cast<uint8_t>(m_state[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(m_state[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(m_state[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(m_state[i]);
    }
    return out;
}

Sha1Digest Sha1::digest(const uint8_t* data, size_t size)
{
    Sha1 hash;
    hash.update(data, size);
    return hash.finish();
}

HmacSha1::HmacSha1(const uint8_t* key, size_t keySize)
{
    uint8_t padded[64] = { };
    if (keySize > 64) {
        auto hashed = Sha1::digest(key, keySize);
        memcpy(padded, hashed.data(), hashed.size());
    } else if (keySize) {
        memcpy(padded, key, keySize);
    }
    uint8_t innerKey[64];
    for (int i = 0; i < 64; ++i) {
        innerKey[i] = padded[i] ^ 0x36;
        m_outerKey[i] = padded[i] ^ 0x5c;
    }
    m_inner.update(innerKey, sizeof(innerKey));
}

Sha1Digest HmacSha1::finish()
{
    auto inner = m_inner.finish();
    Sha1 outer;
    outer.update(m_outerKey, sizeof(m_outerKey));
    outer.update(inner.data(), inner.size());
    return outer.finish();
}

Sha1Digest HmacSha1::mac(const uint8_t* key, size_t keySize, const uint8_t* data, size_t size)
{
    HmacSha1 hmac(key, keySize);
    hmac.update(data, size);
    return hmac.finish();
}

void pbkdf2Sha1(const uint8_t* password, size_t passwordSize, const uint8_t* salt, size_t saltSize, uint32_t iterations,
    uint8_t* out, size_t size)
{
    for (uint32_t blockIndex = 1; size; ++blockIndex) {
        uint8_t counter[4] = { static_cast<uint8_t>(blockIndex >> 24), static_cast<uint8_t>(blockIndex >> 16),
            static_cast<uint8_t>(blockIndex >> 8), static_cast<uint8_t>(blockIndex) };
        HmacSha1 first(password, passwordSize);
        first.update(salt, saltSize);
        first.update(counter, sizeof(counter));
        Sha1Digest u = first.finish();
        Sha1Digest t = u;
        for (uint32_t i = 1; i < iterations; ++i) {
            u = HmacSha1::mac(password, passwordSize, u.data(), u.size());
            for (size_t j = 0; j < t.size(); ++j)
                t[j] ^= u[j];
        }
        size_t take = size < t.size() ? size : t.size();
        memcpy(out, t.data(), take);
        out += take;
        size -= take;
    }
}

bool equalConstantTime(const uint8_t* a, const uint8_t* b, size_t size)
{
    uint8_t difference = 0;
    for (size_t i = 0; i < size; ++i)
        difference |= a[i] ^ b[i];
    return !difference;
}

} // namespace App
