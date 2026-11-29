// The login an addUser request carries, and how it comes out of the request.
//
// The outer blob is base64 of a 16-byte IV, the ciphertext and a 20-byte HMAC-SHA1 of the
// ciphertext. Its keys come from the DH shared secret: base = SHA1(secret)[0:16],
// checksum = HMAC-SHA1(base, "checksum"), encryption = HMAC-SHA1(base, "encryption")[0:16]. The
// HMAC is checked before anything is decrypted, and then it's AES-128-CTR.
//
// What comes out is base64 again, of the login blob: AES-192-ECB with the key
// SHA1(PBKDF2-HMAC-SHA1(SHA1(deviceID), userName, 256 rounds, 20 bytes)) followed by 20 as a
// big-endian 32-bit number, then each byte from the end back to byte 16 XORed with the one 16
// before it. Inside: a byte, a length-prefixed name, a byte, the auth type, a byte and the
// length-prefixed auth data, the lengths and type as one- or two-byte varints.
//
// The layout and key derivation follow librespot's discovery server and Credentials::with_blob.

#pragma once

#include "DiffieHellman.h"

#include <cstdint>
#include <string>
#include <vector>

namespace App {

struct LoginMaterial {
    std::string userName;
    uint32_t authType { 0 };
    std::vector<uint8_t> authData;

    // Overwrites the auth data with zeros and empties it all.
    void wipe();
    ~LoginMaterial() { wipe(); }
};

enum class BlobError {
    None,
    // blob or clientKey isn't base64.
    Encoding,
    // The phone's public value isn't one the group takes.
    Key,
    // Too short to hold an IV and an HMAC.
    Short,
    // The HMAC didn't match: the wrong key, or a changed blob.
    Mac,
    // The decrypted login blob isn't the shape it has to be.
    Login,
};

const char* blobErrorName(BlobError);

// The outer and inner decrypt in one. deviceId is the 40 hex characters getInfo hands out.
BlobError openAddUserBlob(const DiffieHellman&, const std::string& deviceId, const std::string& userName,
    const std::string& blob, const std::string& clientKey, LoginMaterial& out);

// The steps on their own, for the tests.
// The AES-128-CTR plaintext of a decoded outer blob, after the HMAC check.
BlobError openOuterBlob(const std::vector<uint8_t>& sharedSecret, const std::vector<uint8_t>& blob, std::vector<uint8_t>& out);
// The login from the outer blob's plaintext, which is base64 of the login blob.
BlobError openLoginBlob(const std::string& deviceId, const std::string& userName, const std::vector<uint8_t>& text,
    LoginMaterial& out);

} // namespace App
