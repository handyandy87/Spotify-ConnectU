// Ogg pages read strictly, for the player's own bookkeeping beside the decoder: where pages start,
// their granule positions for seeking, and the page Spotify puts in front of the Vorbis stream.
//
// The first 167 bytes of a decrypted file are one Ogg page of Spotify's own, packet type 0x81, with
// a seek table, the ReplayGain floats and a marker. The floats are at byte 144: track gain in dB,
// track peak, album gain in dB, album peak, each a little-endian float. The decoder starts at
// byte 167.
// The 167 bytes and the floats' place follow librespot's normalization data.
#pragma once

#include <cstddef>
#include <cstdint>

namespace App {

constexpr size_t kSpotifyHeaderBytes = 167;
constexpr size_t kNormalizationOffset = 144;

inline uint32_t readLe32(const uint8_t* data)
{
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
}

struct OggPageInfo {
    size_t size { 0 };
    // -1 when no packet ends on the page.
    int64_t granule { -1 };
    uint32_t serial { 0 };
    uint32_t sequence { 0 };
    uint8_t flags { 0 };
};

enum class OggResult { Page, NeedMore, Bad };

// The page at data: the capture pattern, version 0, the lacing values and the CRC.
OggResult readOggPage(const uint8_t* data, size_t size, OggPageInfo&);
// The offset of the first whole, good page at or after data, or -1 when none is in the bytes.
long findOggPage(const uint8_t* data, size_t size, OggPageInfo&);
uint32_t oggCrc(const uint8_t* data, size_t size);

struct Normalization {
    float trackGainDb { 0 };
    float trackPeak { 1 };
    float albumGainDb { 0 };
    float albumPeak { 1 };
};

// From the decrypted file's first bytes. False when there aren't 160 of them or the numbers make
// no sense: a gain past +-60 dB or a peak that isn't between 0 and 16.
bool readNormalization(const uint8_t* head, size_t size, Normalization&);
// The track gain as a multiplier, held to 1 / peak so the peak stays under full scale, and to
// kMaxNormalizationGain.
float normalizationFactor(const Normalization&);
constexpr float kMaxNormalizationGain = 4.0f;

} // namespace App
