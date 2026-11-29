// SHA-1, HMAC-SHA1 and PBKDF2-HMAC-SHA1, for the pairing's key derivation. Byte-oriented, so it gives
// the same answer on a big-endian console and a little-endian Mac.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace App {

using Sha1Digest = std::array<uint8_t, 20>;

class Sha1 {
public:
    Sha1();
    void update(const uint8_t* data, size_t size);
    Sha1Digest finish();

    static Sha1Digest digest(const uint8_t* data, size_t size);

private:
    void block(const uint8_t* data);

    uint32_t m_state[5];
    uint8_t m_buffer[64];
    size_t m_buffered { 0 };
    uint64_t m_bytes { 0 };
};

class HmacSha1 {
public:
    HmacSha1(const uint8_t* key, size_t keySize);
    void update(const uint8_t* data, size_t size) { m_inner.update(data, size); }
    Sha1Digest finish();

    static Sha1Digest mac(const uint8_t* key, size_t keySize, const uint8_t* data, size_t size);

private:
    Sha1 m_inner;
    uint8_t m_outerKey[64];
};

// Fills out with size bytes of PBKDF2 with HMAC-SHA1.
void pbkdf2Sha1(const uint8_t* password, size_t passwordSize, const uint8_t* salt, size_t saltSize, uint32_t iterations,
    uint8_t* out, size_t size);

// Compares in a time that doesn't depend on where the first difference is.
bool equalConstantTime(const uint8_t* a, const uint8_t* b, size_t size);

} // namespace App
