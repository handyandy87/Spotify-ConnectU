// RSASSA-PKCS1-v1_5 with SHA-1, verify only, for the access point's signature over its DH value.
// The modular exponentiation is modExp from DiffieHellman.h.

#pragma once

#include <cstddef>
#include <cstdint>

namespace App {

// Whether signature is a PKCS #1 v1.5 SHA-1 signature of message under the public key (modulus,
// exponent), all big-endian. The signature has to be exactly as long as the modulus, and the
// decoded block has to match the expected one byte for byte.
bool rsaVerifySha1(const uint8_t* modulus, size_t modulusSize, const uint8_t* exponent, size_t exponentSize,
    const uint8_t* message, size_t messageSize, const uint8_t* signature, size_t signatureSize);

// The access point's public key: a 2048-bit modulus and exponent 65537.
const uint8_t* apServerModulus();
constexpr size_t kApServerModulusBytes = 256;
constexpr uint8_t kApServerExponent[] = { 0x01, 0x00, 0x01 };

} // namespace App
