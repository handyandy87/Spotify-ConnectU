// An Ogg Vorbis decoder fed in pieces: stb_vorbis's pushdata side, taking all its memory from one
// arena given at the start, so a stream can't make it allocate more. Its output comes out as
// interleaved 16-bit samples with a gain applied, held to full scale.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

struct stb_vorbis;

namespace App {

// 44.1 kHz stereo needs 192 KiB at 70 kbit/s and under 256 KiB at 500 kbit/s; a stream that needs
// more than this fails to open.
constexpr size_t kVorbisArenaBytes = 320 * 1024;
// The longest frame Vorbis has, 8192-sample blocks, gives 4096 frames.
constexpr size_t kVorbisMaxFrames = 4096;
constexpr int kVorbisMaxChannels = 2;

class VorbisStream {
public:
    enum class Status {
        // It needs more bytes than it was given.
        NeedMore,
        // It took some bytes, and frames() may have some.
        Took,
        // The stream is broken or needs more memory than the arena.
        Failed,
    };

    explicit VorbisStream(size_t arenaBytes = kVorbisArenaBytes);
    ~VorbisStream();
    VorbisStream(const VorbisStream&) = delete;
    VorbisStream& operator=(const VorbisStream&) = delete;

    // Before the headers are read, the bytes must start with the identification header's page.
    // After, one frame. used is how many of the bytes it took.
    Status decode(const uint8_t* data, size_t size, size_t& used);
    // The next bytes don't follow the last ones; it finds the next page and goes on from there.
    void flush();

    bool opened() const { return m_vorbis != nullptr; }
    uint32_t sampleRate() const { return m_rate; }
    int channels() const { return m_channels; }
    // Samples from the start of the stream of the frame after the last decode, -1 while unknown.
    int64_t sampleOffset() const;
    // The stb_vorbis error of the last failure.
    int error() const { return m_error; }

    // What the last decode gave, interleaved.
    const int16_t* pcm() const { return m_pcm.data(); }
    size_t frames() const { return m_frames; }
    // Samples the gain pushed past full scale and were held there, in all.
    uint64_t clipped() const { return m_clipped; }
    void setGain(float gain) { m_gain = gain; }

    size_t arenaBytes() const { return m_arena.size(); }

private:
    std::vector<char> m_arena;
    stb_vorbis* m_vorbis { nullptr };
    uint32_t m_rate { 0 };
    int m_channels { 0 };
    int m_error { 0 };
    float m_gain { 1 };
    std::vector<int16_t> m_pcm;
    size_t m_frames { 0 };
    uint64_t m_clipped { 0 };
};

} // namespace App
