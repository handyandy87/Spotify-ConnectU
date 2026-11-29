#include "OggPages.h"

#include <cmath>
#include <cstring>

namespace App {

namespace {

uint32_t readLe32(const uint8_t* data)
{
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
}

float readFloat(const uint8_t* data)
{
    uint32_t bits = readLe32(data);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

struct CrcTable {
    uint32_t entries[256];
    CrcTable()
    {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t value = i << 24;
            for (int bit = 0; bit < 8; ++bit)
                value = (value & 0x80000000u) ? (value << 1) ^ 0x04c11db7u : value << 1;
            entries[i] = value;
        }
    }
};

} // namespace

static uint32_t crcExtend(uint32_t crc, const uint8_t* data, size_t size)
{
    static const CrcTable table;
    for (size_t i = 0; i < size; ++i)
        crc = (crc << 8) ^ table.entries[((crc >> 24) ^ data[i]) & 0xff];
    return crc;
}

uint32_t oggCrc(const uint8_t* data, size_t size)
{
    return crcExtend(0, data, size);
}

OggResult readOggPage(const uint8_t* data, size_t size, OggPageInfo& out)
{
    if (size < 4)
        return memcmp(data, "OggS", size) ? OggResult::Bad : OggResult::NeedMore;
    if (memcmp(data, "OggS", 4))
        return OggResult::Bad;
    if (size < 27)
        return OggResult::NeedMore;
    if (data[4] != 0)
        return OggResult::Bad;
    size_t segments = data[26];
    if (size < 27 + segments)
        return OggResult::NeedMore;
    size_t body = 0;
    for (size_t i = 0; i < segments; ++i)
        body += data[27 + i];
    size_t total = 27 + segments + body;
    if (size < total)
        return OggResult::NeedMore;
    // The CRC runs over the page with its own field as zeros.
    static const uint8_t zero[4] = { };
    uint32_t crc = crcExtend(0, data, 22);
    crc = crcExtend(crc, zero, 4);
    crc = crcExtend(crc, data + 26, total - 26);
    if (crc != readLe32(data + 22))
        return OggResult::Bad;
    out.size = total;
    out.flags = data[5];
    uint64_t granule = 0;
    for (int i = 7; i >= 0; --i)
        granule = (granule << 8) | data[6 + i];
    out.granule = static_cast<int64_t>(granule);
    out.serial = readLe32(data + 14);
    out.sequence = readLe32(data + 18);
    return OggResult::Page;
}

long findOggPage(const uint8_t* data, size_t size, OggPageInfo& out)
{
    for (size_t at = 0; at + 4 <= size; ++at) {
        if (data[at] != 'O' || memcmp(data + at, "OggS", 4))
            continue;
        if (readOggPage(data + at, size - at, out) == OggResult::Page)
            return static_cast<long>(at);
    }
    return -1;
}

bool readNormalization(const uint8_t* head, size_t size, Normalization& out)
{
    if (size < kNormalizationOffset + 16)
        return false;
    const uint8_t* at = head + kNormalizationOffset;
    Normalization value;
    value.trackGainDb = readFloat(at);
    value.trackPeak = readFloat(at + 4);
    value.albumGainDb = readFloat(at + 8);
    value.albumPeak = readFloat(at + 12);
    auto gainOk = [](float gain) { return std::isfinite(gain) && gain > -60.0f && gain < 60.0f; };
    auto peakOk = [](float peak) { return std::isfinite(peak) && peak > 0.0f && peak < 16.0f; };
    if (!gainOk(value.trackGainDb) || !peakOk(value.trackPeak))
        return false;
    // Only the track's gain is used; an album pair that doesn't read takes the track's.
    if (!gainOk(value.albumGainDb) || !peakOk(value.albumPeak)) {
        value.albumGainDb = value.trackGainDb;
        value.albumPeak = value.trackPeak;
    }
    out = value;
    return true;
}

float normalizationFactor(const Normalization& value)
{
    float factor = std::pow(10.0f, value.trackGainDb / 20.0f);
    if (value.trackPeak > 0 && factor * value.trackPeak > 1.0f)
        factor = 1.0f / value.trackPeak;
    if (factor > kMaxNormalizationGain)
        factor = kMaxNormalizationGain;
    return factor;
}

} // namespace App
