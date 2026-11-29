#include "Aes.h"

#include <cstring>

namespace App {

namespace {

uint8_t xtime(uint8_t x)
{
    return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0));
}

uint8_t multiply(uint8_t a, uint8_t b)
{
    uint8_t product = 0;
    while (b) {
        if (b & 1)
            product ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return product;
}

struct Boxes {
    uint8_t forward[256];
    uint8_t inverse[256];

    Boxes()
    {
        // The S-box from the multiplicative inverse in GF(2^8) and the affine map, built once.
        for (int i = 0; i < 256; ++i) {
            uint8_t inverseOf = 0;
            for (int j = 1; j < 256 && i; ++j) {
                if (multiply(static_cast<uint8_t>(i), static_cast<uint8_t>(j)) == 1) {
                    inverseOf = static_cast<uint8_t>(j);
                    break;
                }
            }
            uint8_t s = inverseOf;
            uint8_t x = inverseOf;
            for (int k = 0; k < 4; ++k) {
                x = static_cast<uint8_t>((x << 1) | (x >> 7));
                s ^= x;
            }
            s ^= 0x63;
            forward[i] = s;
            inverse[s] = static_cast<uint8_t>(i);
        }
    }
};

const Boxes& boxes()
{
    static const Boxes table;
    return table;
}

void addRoundKey(uint8_t state[16], const uint8_t* key)
{
    for (int i = 0; i < 16; ++i)
        state[i] ^= key[i];
}

// The state is column-major, byte r of column c at c * 4 + r, as the input bytes come.
void shiftRows(uint8_t s[16])
{
    uint8_t t[16];
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            t[c * 4 + r] = s[((c + r) % 4) * 4 + r];
    memcpy(s, t, 16);
}

void inverseShiftRows(uint8_t s[16])
{
    uint8_t t[16];
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            t[((c + r) % 4) * 4 + r] = s[c * 4 + r];
    memcpy(s, t, 16);
}

void mixColumns(uint8_t s[16])
{
    for (int c = 0; c < 4; ++c) {
        uint8_t* col = s + c * 4;
        uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        col[0] = static_cast<uint8_t>(xtime(a0) ^ xtime(a1) ^ a1 ^ a2 ^ a3);
        col[1] = static_cast<uint8_t>(a0 ^ xtime(a1) ^ xtime(a2) ^ a2 ^ a3);
        col[2] = static_cast<uint8_t>(a0 ^ a1 ^ xtime(a2) ^ xtime(a3) ^ a3);
        col[3] = static_cast<uint8_t>(xtime(a0) ^ a0 ^ a1 ^ a2 ^ xtime(a3));
    }
}

void inverseMixColumns(uint8_t s[16])
{
    for (int c = 0; c < 4; ++c) {
        uint8_t* col = s + c * 4;
        uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        col[0] = multiply(a0, 14) ^ multiply(a1, 11) ^ multiply(a2, 13) ^ multiply(a3, 9);
        col[1] = multiply(a0, 9) ^ multiply(a1, 14) ^ multiply(a2, 11) ^ multiply(a3, 13);
        col[2] = multiply(a0, 13) ^ multiply(a1, 9) ^ multiply(a2, 14) ^ multiply(a3, 11);
        col[3] = multiply(a0, 11) ^ multiply(a1, 13) ^ multiply(a2, 9) ^ multiply(a3, 14);
    }
}

} // namespace

Aes::Aes(const uint8_t* key, size_t keySize)
{
    if (keySize != 16 && keySize != 24)
        return;
    const auto& box = boxes().forward;
    int words = static_cast<int>(keySize / 4);
    m_rounds = words + 6;
    int total = 4 * (m_rounds + 1);
    memcpy(m_roundKeys, key, keySize);
    uint8_t rcon = 1;
    for (int i = words; i < total; ++i) {
        uint8_t t[4];
        memcpy(t, m_roundKeys + (i - 1) * 4, 4);
        if (i % words == 0) {
            uint8_t first = t[0];
            t[0] = box[t[1]] ^ rcon;
            t[1] = box[t[2]];
            t[2] = box[t[3]];
            t[3] = box[first];
            rcon = xtime(rcon);
        }
        for (int j = 0; j < 4; ++j)
            m_roundKeys[i * 4 + j] = m_roundKeys[(i - words) * 4 + j] ^ t[j];
    }
}

Aes::~Aes()
{
    volatile uint8_t* keys = m_roundKeys;
    for (size_t i = 0; i < sizeof(m_roundKeys); ++i)
        keys[i] = 0;
}

void Aes::encryptBlock(const uint8_t in[16], uint8_t out[16]) const
{
    const auto& box = boxes().forward;
    uint8_t s[16];
    memcpy(s, in, 16);
    addRoundKey(s, m_roundKeys);
    for (int round = 1; round <= m_rounds; ++round) {
        for (auto& b : s)
            b = box[b];
        shiftRows(s);
        if (round != m_rounds)
            mixColumns(s);
        addRoundKey(s, m_roundKeys + round * 16);
    }
    memcpy(out, s, 16);
}

void Aes::decryptBlock(const uint8_t in[16], uint8_t out[16]) const
{
    const auto& box = boxes().inverse;
    uint8_t s[16];
    memcpy(s, in, 16);
    addRoundKey(s, m_roundKeys + m_rounds * 16);
    for (int round = m_rounds - 1; round >= 0; --round) {
        inverseShiftRows(s);
        for (auto& b : s)
            b = box[b];
        addRoundKey(s, m_roundKeys + round * 16);
        if (round)
            inverseMixColumns(s);
    }
    memcpy(out, s, 16);
}

void aesCtr(const Aes& aes, const uint8_t iv[16], uint8_t* data, size_t size)
{
    uint8_t counter[16];
    uint8_t stream[16];
    memcpy(counter, iv, 16);
    for (size_t at = 0; at < size; at += 16) {
        aes.encryptBlock(counter, stream);
        size_t take = size - at < 16 ? size - at : 16;
        for (size_t i = 0; i < take; ++i)
            data[at + i] ^= stream[i];
        for (int i = 15; i >= 0 && !++counter[i]; --i) { }
    }
}

} // namespace App
