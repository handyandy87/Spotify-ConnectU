#include "DiffieHellman.h"

#include <cstring>

namespace App {

namespace {

const uint8_t kPrime[kDhPrimeBytes] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xc9, 0x0f, 0xda, 0xa2, 0x21, 0x68, 0xc2, 0x34,
    0xc4, 0xc6, 0x62, 0x8b, 0x80, 0xdc, 0x1c, 0xd1, 0x29, 0x02, 0x4e, 0x08, 0x8a, 0x67, 0xcc, 0x74,
    0x02, 0x0b, 0xbe, 0xa6, 0x3b, 0x13, 0x9b, 0x22, 0x51, 0x4a, 0x08, 0x79, 0x8e, 0x34, 0x04, 0xdd,
    0xef, 0x95, 0x19, 0xb3, 0xcd, 0x3a, 0x43, 0x1b, 0x30, 0x2b, 0x0a, 0x6d, 0xf2, 0x5f, 0x14, 0x37,
    0x4f, 0xe1, 0x35, 0x6d, 0x6d, 0x51, 0xc2, 0x45, 0xe4, 0x85, 0xb5, 0x76, 0x62, 0x5e, 0x7e, 0xc6,
    0xf4, 0x4c, 0x42, 0xe9, 0xa6, 0x3a, 0x36, 0x20, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

constexpr size_t kMaxLimbs = 64;

// Numbers are little-endian arrays of 32-bit limbs, limb 0 the lowest, whatever the CPU's order.
void load(const uint8_t* bytes, size_t size, uint32_t* limbs, size_t n)
{
    memset(limbs, 0, n * 4);
    for (size_t i = 0; i < size; ++i)
        limbs[i / 4] |= uint32_t(bytes[size - 1 - i]) << (8 * (i % 4));
}

// Whether a >= b, both n limbs.
bool atLeast(const uint32_t* a, const uint32_t* b, size_t n)
{
    for (size_t i = n; i-- > 0;) {
        if (a[i] != b[i])
            return a[i] > b[i];
    }
    return true;
}

// a -= b, both n limbs; the borrow out.
uint32_t subtract(uint32_t* a, const uint32_t* b, size_t n)
{
    uint64_t borrow = 0;
    for (size_t i = 0; i < n; ++i) {
        uint64_t d = uint64_t(a[i]) - b[i] - borrow;
        a[i] = static_cast<uint32_t>(d);
        borrow = (d >> 32) & 1;
    }
    return static_cast<uint32_t>(borrow);
}

struct Montgomery {
    uint32_t m[kMaxLimbs];
    uint32_t rr[kMaxLimbs];
    size_t n;
    uint32_t inverse;

    // out = a * b / R mod m, with R = 2^(32n), a below R and b below m. out may be a or b.
    void multiply(const uint32_t* a, const uint32_t* b, uint32_t* out) const
    {
        uint32_t t[kMaxLimbs + 2] = { };
        for (size_t i = 0; i < n; ++i) {
            uint64_t carry = 0;
            for (size_t j = 0; j < n; ++j) {
                uint64_t sum = uint64_t(a[j]) * b[i] + t[j] + carry;
                t[j] = static_cast<uint32_t>(sum);
                carry = sum >> 32;
            }
            uint64_t sum = uint64_t(t[n]) + carry;
            t[n] = static_cast<uint32_t>(sum);
            t[n + 1] = static_cast<uint32_t>(sum >> 32);

            uint32_t q = t[0] * inverse;
            carry = (uint64_t(q) * m[0] + t[0]) >> 32;
            for (size_t j = 1; j < n; ++j) {
                sum = uint64_t(q) * m[j] + t[j] + carry;
                t[j - 1] = static_cast<uint32_t>(sum);
                carry = sum >> 32;
            }
            sum = uint64_t(t[n]) + carry;
            t[n - 1] = static_cast<uint32_t>(sum);
            t[n] = t[n + 1] + static_cast<uint32_t>(sum >> 32);
        }
        if (t[n] || atLeast(t, m, n))
            subtract(t, m, n);
        memcpy(out, t, n * 4);
    }

    explicit Montgomery(const uint32_t* modulus, size_t limbs)
        : n(limbs)
    {
        memcpy(m, modulus, n * 4);
        // -m^-1 mod 2^32 by Newton's iteration, which doubles the good bits each step.
        uint32_t x = 1;
        for (int i = 0; i < 5; ++i)
            x *= 2 - m[0] * x;
        inverse = 0u - x;
        // R^2 mod m by doubling 1 mod m, 2 * 32n times.
        memset(rr, 0, sizeof(rr));
        rr[0] = 1;
        for (size_t i = 0; i < 64 * n; ++i) {
            uint32_t top = rr[n - 1] >> 31;
            for (size_t j = n; j-- > 1;)
                rr[j] = rr[j] << 1 | rr[j - 1] >> 31;
            rr[0] <<= 1;
            if (top || atLeast(rr, m, n))
                subtract(rr, m, n);
        }
    }
};

} // namespace

const uint8_t* dhPrime()
{
    return kPrime;
}

bool modExp(const uint8_t* base, size_t baseSize, const uint8_t* exponent, size_t exponentSize, const uint8_t* modulus,
    size_t modulusSize, std::vector<uint8_t>& out)
{
    out.clear();
    while (modulusSize && !modulus[0]) {
        ++modulus;
        --modulusSize;
    }
    while (baseSize && !base[0]) {
        ++base;
        --baseSize;
    }
    if (!modulusSize || modulusSize > kMaxLimbs * 4 || !(modulus[modulusSize - 1] & 1) || baseSize > modulusSize)
        return false;
    size_t n = (modulusSize + 3) / 4;
    uint32_t m[kMaxLimbs];
    load(modulus, modulusSize, m, n);
    if (n == 1 && m[0] == 1)
        return true;
    Montgomery mont(m, n);

    uint32_t x[kMaxLimbs];
    load(base, baseSize, x, n);
    // Montgomery form of the base, which also reduces a base at or above the modulus.
    uint32_t table[16][kMaxLimbs];
    mont.multiply(x, mont.rr, table[1]);
    uint32_t one[kMaxLimbs] = { 1 };
    mont.multiply(one, mont.rr, table[0]);
    for (int i = 2; i < 16; ++i)
        mont.multiply(table[i - 1], table[1], table[i]);

    uint32_t result[kMaxLimbs];
    memcpy(result, table[0], n * 4);
    for (size_t i = 0; i < exponentSize; ++i) {
        for (int half = 0; half < 2; ++half) {
            for (int s = 0; s < 4; ++s)
                mont.multiply(result, result, result);
            unsigned window = half ? exponent[i] & 15 : exponent[i] >> 4;
            if (window)
                mont.multiply(result, table[window], result);
        }
    }
    mont.multiply(result, one, result);

    for (size_t i = n * 4; i-- > 0;) {
        uint8_t byte = static_cast<uint8_t>(result[i / 4] >> (8 * (i % 4)));
        if (byte || !out.empty())
            out.push_back(byte);
    }
    volatile uint32_t* wipe = &table[0][0];
    for (size_t i = 0; i < sizeof(table) / 4; ++i)
        wipe[i] = 0;
    return true;
}

bool DiffieHellman::generate(Random& random)
{
    uint8_t key[kDhPrivateBytes];
    if (!random.fill(key, sizeof(key)))
        return false;
    bool ok = setPrivateKey(key, sizeof(key));
    volatile uint8_t* wipe = key;
    for (size_t i = 0; i < sizeof(key); ++i)
        wipe[i] = 0;
    return ok;
}

bool DiffieHellman::setPrivateKey(const uint8_t* key, size_t size)
{
    m_public.clear();
    if (!size || size > kDhPrivateBytes)
        return false;
    m_private.assign(key, key + size);
    const uint8_t generator = 2;
    return modExp(&generator, 1, m_private.data(), m_private.size(), kPrime, sizeof(kPrime), m_public) && !m_public.empty();
}

bool DiffieHellman::sharedSecret(const uint8_t* remote, size_t size, std::vector<uint8_t>& out) const
{
    out.clear();
    if (!ready())
        return false;
    while (size && !remote[0]) {
        ++remote;
        --size;
    }
    if (size > kDhPrimeBytes)
        return false;
    uint32_t value[kDhPrimeBytes / 4];
    uint32_t p[kDhPrimeBytes / 4];
    load(remote, size, value, kDhPrimeBytes / 4);
    load(kPrime, sizeof(kPrime), p, kDhPrimeBytes / 4);
    // 0, 1, p - 1 and anything at or above p give away the secret or aren't group members.
    uint32_t two[kDhPrimeBytes / 4] = { 2 };
    uint32_t top[kDhPrimeBytes / 4];
    memcpy(top, p, sizeof(p));
    subtract(top, two, kDhPrimeBytes / 4);
    if (!atLeast(value, two, kDhPrimeBytes / 4) || !atLeast(top, value, kDhPrimeBytes / 4))
        return false;
    return modExp(remote, size, m_private.data(), m_private.size(), kPrime, sizeof(kPrime), out);
}

DiffieHellman::~DiffieHellman()
{
    volatile uint8_t* wipe = m_private.data();
    for (size_t i = 0; i < m_private.size(); ++i)
        wipe[i] = 0;
}

} // namespace App
