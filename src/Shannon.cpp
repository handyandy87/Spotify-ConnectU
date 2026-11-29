#include "Shannon.h"

#include <cstring>

namespace App {

namespace {

constexpr int kN = 16;
// Where key words and MAC words go into the register.
constexpr int kKeyP = 13;
constexpr uint32_t kInitKonst = 0x6996c53a;

inline uint32_t rotl(uint32_t x, int c)
{
    return x << c | x >> (32 - c);
}

inline uint32_t sbox1(uint32_t w)
{
    w ^= rotl(w, 5) | rotl(w, 7);
    w ^= rotl(w, 19) | rotl(w, 22);
    return w;
}

inline uint32_t sbox2(uint32_t w)
{
    w ^= rotl(w, 7) | rotl(w, 22);
    w ^= rotl(w, 5) | rotl(w, 19);
    return w;
}

inline uint32_t loadLe(const uint8_t* b)
{
    return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}

inline void storeLe(uint8_t* b, uint32_t w)
{
    b[0] = static_cast<uint8_t>(w);
    b[1] = static_cast<uint8_t>(w >> 8);
    b[2] = static_cast<uint8_t>(w >> 16);
    b[3] = static_cast<uint8_t>(w >> 24);
}

} // namespace

void Shannon::cycle()
{
    uint32_t t = m_r[12] ^ m_r[13] ^ m_konst;
    t = sbox1(t) ^ rotl(m_r[0], 1);
    for (int i = 1; i < kN; ++i)
        m_r[i - 1] = m_r[i];
    m_r[kN - 1] = t;
    t = sbox2(m_r[2] ^ m_r[15]);
    m_r[0] ^= t;
    m_sbuf = t ^ m_r[8] ^ m_r[12];
}

void Shannon::crc(uint32_t word)
{
    uint32_t t = m_crc[0] ^ m_crc[2] ^ m_crc[15] ^ word;
    for (int i = 1; i < kN; ++i)
        m_crc[i - 1] = m_crc[i];
    m_crc[kN - 1] = t;
}

void Shannon::mac(uint32_t word)
{
    crc(word);
    m_r[kKeyP] ^= word;
}

void Shannon::initState()
{
    m_r[0] = 1;
    m_r[1] = 1;
    for (int i = 2; i < kN; ++i)
        m_r[i] = m_r[i - 1] + m_r[i - 2];
    m_konst = kInitKonst;
}

void Shannon::diffuse()
{
    for (int i = 0; i < kN; ++i)
        cycle();
}

void Shannon::loadKey(const uint8_t* key, size_t size)
{
    size_t i = 0;
    for (; i + 4 <= size; i += 4) {
        m_r[kKeyP] ^= loadLe(key + i);
        cycle();
    }
    if (i < size) {
        uint8_t last[4] = { };
        memcpy(last, key + i, size - i);
        m_r[kKeyP] ^= loadLe(last);
        cycle();
    }
    m_r[kKeyP] ^= static_cast<uint32_t>(size);
    cycle();
    memcpy(m_crc, m_r, sizeof(m_r));
    diffuse();
    for (int j = 0; j < kN; ++j)
        m_r[j] ^= m_crc[j];
}

void Shannon::key(const uint8_t* key, size_t size)
{
    initState();
    loadKey(key, size);
    m_konst = m_r[0];
    memcpy(m_init, m_r, sizeof(m_r));
    m_nbuf = 0;
}

void Shannon::nonce(uint32_t counter)
{
    uint8_t bytes[4] = { static_cast<uint8_t>(counter >> 24), static_cast<uint8_t>(counter >> 16),
        static_cast<uint8_t>(counter >> 8), static_cast<uint8_t>(counter) };
    memcpy(m_r, m_init, sizeof(m_r));
    m_konst = kInitKonst;
    loadKey(bytes, sizeof(bytes));
    m_konst = m_r[0];
    m_nbuf = 0;
}

void Shannon::encrypt(uint8_t* data, size_t size)
{
    size_t i = 0;
    if (m_nbuf) {
        while (m_nbuf && i < size) {
            m_mbuf ^= uint32_t(data[i]) << (32 - m_nbuf);
            data[i] ^= static_cast<uint8_t>(m_sbuf >> (32 - m_nbuf));
            m_nbuf -= 8;
            ++i;
        }
        if (m_nbuf)
            return;
        mac(m_mbuf);
    }
    for (; i + 4 <= size; i += 4) {
        cycle();
        uint32_t word = loadLe(data + i);
        mac(word);
        storeLe(data + i, word ^ m_sbuf);
    }
    if (i < size) {
        cycle();
        m_mbuf = 0;
        m_nbuf = 32;
        while (m_nbuf && i < size) {
            m_mbuf ^= uint32_t(data[i]) << (32 - m_nbuf);
            data[i] ^= static_cast<uint8_t>(m_sbuf >> (32 - m_nbuf));
            m_nbuf -= 8;
            ++i;
        }
    }
}

void Shannon::decrypt(uint8_t* data, size_t size)
{
    size_t i = 0;
    if (m_nbuf) {
        while (m_nbuf && i < size) {
            data[i] ^= static_cast<uint8_t>(m_sbuf >> (32 - m_nbuf));
            m_mbuf ^= uint32_t(data[i]) << (32 - m_nbuf);
            m_nbuf -= 8;
            ++i;
        }
        if (m_nbuf)
            return;
        mac(m_mbuf);
    }
    for (; i + 4 <= size; i += 4) {
        cycle();
        uint32_t word = loadLe(data + i) ^ m_sbuf;
        mac(word);
        storeLe(data + i, word);
    }
    if (i < size) {
        cycle();
        m_mbuf = 0;
        m_nbuf = 32;
        while (m_nbuf && i < size) {
            data[i] ^= static_cast<uint8_t>(m_sbuf >> (32 - m_nbuf));
            m_mbuf ^= uint32_t(data[i]) << (32 - m_nbuf);
            m_nbuf -= 8;
            ++i;
        }
    }
}

void Shannon::finish(uint8_t* out, size_t size)
{
    if (m_nbuf)
        mac(m_mbuf);
    cycle();
    m_r[kKeyP] ^= kInitKonst ^ (static_cast<uint32_t>(m_nbuf) << 3);
    m_nbuf = 0;
    for (int i = 0; i < kN; ++i)
        m_r[i] ^= m_crc[i];
    diffuse();
    for (size_t i = 0; i < size; i += 4) {
        cycle();
        uint8_t word[4];
        storeLe(word, m_sbuf);
        memcpy(out + i, word, size - i < 4 ? size - i : 4);
    }
}

void Shannon::wipe()
{
    volatile uint32_t* words[] = { m_r, m_crc, m_init };
    for (auto* w : words) {
        for (int i = 0; i < kN; ++i)
            w[i] = 0;
    }
    volatile uint32_t* scalars[] = { &m_konst, &m_sbuf, &m_mbuf };
    for (auto* s : scalars)
        *s = 0;
    m_nbuf = 0;
}

void PacketEncoder::key(const uint8_t* key, size_t size)
{
    m_cipher.key(key, size);
    m_counter = 0;
}

bool PacketEncoder::encode(uint8_t cmd, const uint8_t* payload, size_t size, std::vector<uint8_t>& out)
{
    if (size > kMaxPacketPayload)
        return false;
    out.resize(kPacketHeaderBytes + size + kShannonMacBytes);
    out[0] = cmd;
    out[1] = static_cast<uint8_t>(size >> 8);
    out[2] = static_cast<uint8_t>(size);
    if (size)
        memcpy(out.data() + kPacketHeaderBytes, payload, size);
    m_cipher.nonce(m_counter++);
    m_cipher.encrypt(out.data(), kPacketHeaderBytes + size);
    m_cipher.finish(out.data() + kPacketHeaderBytes + size, kShannonMacBytes);
    return true;
}

void PacketDecoder::key(const uint8_t* key, size_t size)
{
    m_cipher.key(key, size);
    m_counter = 0;
    m_buffer.clear();
    m_at = 0;
    m_haveHeader = false;
    m_broken = false;
}

void PacketDecoder::push(const uint8_t* data, size_t size)
{
    if (m_broken)
        return;
    // What's been taken goes before the buffer grows past it.
    if (m_at && m_at >= m_buffer.size() / 2) {
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + static_cast<std::ptrdiff_t>(m_at));
        m_at = 0;
    }
    m_buffer.insert(m_buffer.end(), data, data + size);
}

PacketDecoder::Result PacketDecoder::take()
{
    if (m_broken)
        return Result::BadMac;
    if (!m_haveHeader) {
        if (pending() < kPacketHeaderBytes)
            return Result::NeedMore;
        uint8_t header[kPacketHeaderBytes];
        memcpy(header, m_buffer.data() + m_at, kPacketHeaderBytes);
        m_cipher.nonce(m_counter++);
        m_cipher.decrypt(header, kPacketHeaderBytes);
        m_at += kPacketHeaderBytes;
        m_cmd = header[0];
        m_length = static_cast<uint16_t>(header[1] << 8 | header[2]);
        m_haveHeader = true;
    }
    if (pending() < size_t(m_length) + kShannonMacBytes)
        return Result::NeedMore;
    m_payload.assign(m_buffer.begin() + static_cast<std::ptrdiff_t>(m_at),
        m_buffer.begin() + static_cast<std::ptrdiff_t>(m_at + m_length));
    if (m_length)
        m_cipher.decrypt(m_payload.data(), m_payload.size());
    m_at += m_length;
    uint8_t mac[kShannonMacBytes];
    m_cipher.finish(mac, sizeof(mac));
    bool good = true;
    for (size_t i = 0; i < kShannonMacBytes; ++i)
        good &= mac[i] == m_buffer[m_at + i];
    m_at += kShannonMacBytes;
    m_haveHeader = false;
    if (!good) {
        m_broken = true;
        m_payload.clear();
        return Result::BadMac;
    }
    return Result::Packet;
}

} // namespace App
