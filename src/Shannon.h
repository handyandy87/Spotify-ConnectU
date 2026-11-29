// Shannon, the stream cipher with a MAC that the access point's packets go through after the
// handshake, and the packet framing on top of it.
//
// The cipher is 16 32-bit words of LFSR state and 16 of CRC. Bytes go in and out of words
// little-endian, which this does byte by byte, so the console and the Mac agree. key() takes the
// 32-byte key, nonce() the packet counter as 4 big-endian bytes, and the stream state carries
// across encrypt() and decrypt() calls until finish() writes the MAC.
//
// A packet is cmd (1 byte), the payload's length (16 bits, big-endian) and the payload, encrypted
// as one stream under nonce(counter), then the 4-byte MAC. Each direction has its own key and its
// own counter from 0, one step per packet.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace App {

class Shannon {
public:
    void key(const uint8_t* key, size_t size);
    void nonce(uint32_t counter);
    void encrypt(uint8_t* data, size_t size);
    void decrypt(uint8_t* data, size_t size);
    // The MAC over what went through since nonce(), size bytes of it.
    void finish(uint8_t* out, size_t size);
    // Zeros every word, so no key stays in memory.
    void wipe();
    ~Shannon() { wipe(); }

private:
    void cycle();
    void crc(uint32_t word);
    void mac(uint32_t word);
    void initState();
    void loadKey(const uint8_t* key, size_t size);
    void diffuse();

    uint32_t m_r[16] { };
    uint32_t m_crc[16] { };
    uint32_t m_init[16] { };
    uint32_t m_konst { 0 };
    uint32_t m_sbuf { 0 };
    uint32_t m_mbuf { 0 };
    int m_nbuf { 0 };
};

constexpr size_t kShannonMacBytes = 4;
constexpr size_t kPacketHeaderBytes = 3;
constexpr size_t kMaxPacketPayload = 65535;

// Encrypts packets for one direction.
class PacketEncoder {
public:
    void key(const uint8_t* key, size_t size);
    // The packet's bytes on the wire. False, with nothing made, when the payload is over 65535 bytes.
    bool encode(uint8_t cmd, const uint8_t* payload, size_t size, std::vector<uint8_t>& out);
    uint32_t counter() const { return m_counter; }

private:
    Shannon m_cipher;
    uint32_t m_counter { 0 };
};

// Decrypts packets for one direction from bytes in whatever pieces they arrive.
class PacketDecoder {
public:
    enum class Result {
        // Nothing whole yet.
        NeedMore,
        // A packet: cmd() and payload() hold it until the next take().
        Packet,
        // The MAC didn't match. The connection is done for: nothing after it can be decrypted.
        BadMac,
    };

    void key(const uint8_t* key, size_t size);
    // Adds bytes to what's waiting.
    void push(const uint8_t* data, size_t size);
    // Takes the next whole packet out of what's waiting, if there is one.
    Result take();
    uint8_t cmd() const { return m_cmd; }
    const std::vector<uint8_t>& payload() const { return m_payload; }
    uint32_t counter() const { return m_counter; }
    // Bytes waiting that aren't a whole packet yet.
    size_t pending() const { return m_buffer.size() - m_at; }

private:
    Shannon m_cipher;
    uint32_t m_counter { 0 };
    std::vector<uint8_t> m_buffer;
    size_t m_at { 0 };
    // The header of the packet being read, once it's decrypted.
    bool m_haveHeader { false };
    uint8_t m_cmd { 0 };
    uint16_t m_length { 0 };
    std::vector<uint8_t> m_payload;
    bool m_broken { false };
};

} // namespace App
