// AES with 128- and 192-bit keys, one block at a time, plus CTR mode. The pairing blob is CTR with
// AES-128 and the login blob inside it is ECB with AES-192. Byte-oriented and table-light: it runs
// once per pairing, so speed doesn't matter and the same code runs on the console and the Mac.

#pragma once

#include <cstddef>
#include <cstdint>

namespace App {

class Aes {
public:
    // keySize is 16 or 24. Anything else leaves it unusable and valid() false.
    Aes(const uint8_t* key, size_t keySize);
    ~Aes();

    bool valid() const { return m_rounds != 0; }
    void encryptBlock(const uint8_t in[16], uint8_t out[16]) const;
    void decryptBlock(const uint8_t in[16], uint8_t out[16]) const;

private:
    uint8_t m_roundKeys[16 * 13];
    int m_rounds { 0 };
};

// XORs the keystream into data in place. The counter is the whole 16-byte IV as one big-endian
// number, the way the pairing blob counts.
void aesCtr(const Aes&, const uint8_t iv[16], uint8_t* data, size_t size);

} // namespace App
