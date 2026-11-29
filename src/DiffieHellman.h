// The pairing's Diffie-Hellman: generator 2 and the 768-bit prime of RFC 2409's first Oakley group,
// with a 95-byte private exponent, the group and sizes the service's receivers use. Numbers go in
// and out as big-endian bytes with the leading zero bytes left off, which is also what the key
// derivation hashes.
//
// The modular exponentiation is Montgomery multiplication on 32-bit limbs with a 4-bit window. It
// takes neither a constant time nor any hardware help.

#pragma once

#include "Random.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace App {

constexpr size_t kDhPrimeBytes = 96;
constexpr size_t kDhPrivateBytes = 95;

// base^exponent mod modulus into out, big-endian with no leading zeros (empty for 0). The modulus is
// odd and at most 256 bytes, and base has no more bytes than the modulus; false otherwise.
bool modExp(const uint8_t* base, size_t baseSize, const uint8_t* exponent, size_t exponentSize, const uint8_t* modulus,
    size_t modulusSize, std::vector<uint8_t>& out);

class DiffieHellman {
public:
    // A new private key from random. False, with no key, when random had nothing to give.
    bool generate(Random&);
    // A fixed private key, for the tests. Big-endian, at most kDhPrivateBytes.
    bool setPrivateKey(const uint8_t* key, size_t size);
    bool ready() const { return !m_public.empty(); }

    const std::vector<uint8_t>& publicKey() const { return m_public; }
    // The shared secret from the other side's public value. False when that value is longer than
    // the prime or isn't between 2 and p - 2.
    bool sharedSecret(const uint8_t* remote, size_t size, std::vector<uint8_t>& out) const;

    ~DiffieHellman();

private:
    std::vector<uint8_t> m_private;
    std::vector<uint8_t> m_public;
};

const uint8_t* dhPrime();

} // namespace App
