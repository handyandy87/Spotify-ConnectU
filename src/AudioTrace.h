// CONNECT_AUDIO_TRACE=1: once a second, how loud the samples going to the sink were, as numbers.
// The peak and RMS of the left and right channel after the gain, and the RMS of what is left of
// each below about 150 Hz, all in dBFS, so a drop-out in the bass shows as that RMS falling while
// the rest holds, and one before the sink shows as all of them falling. No sample is kept or printed.
// One thread feeds it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace App {

class AudioTrace {
public:
    // The bass band is everything under this, from two one-pole filters in a row.
    static constexpr float kBassHz = 150.0f;
    static constexpr uint64_t kPeriodMs = 1000;

    // What the player knows when the line is made.
    struct Context {
        float gain { 1 };
        uint64_t clipped { 0 };
        size_t sinkQueued { 0 };
        size_t decodedWaiting { 0 };
        unsigned lateFrames { 0 };
        unsigned underruns { 0 };
    };

    // A new stream opens: the filters start from silence at this rate.
    void begin(uint32_t sampleRate, int channels);
    // Interleaved samples as written to the sink.
    void add(const int16_t* samples, size_t frames);
    // Whether a line is due.
    bool due(uint64_t nowMs) const { return nowMs - m_since >= kPeriodMs; }
    // The line for the period so far, and a new period. Empty when nothing was fed and the sink
    // isn't playing.
    std::string take(uint64_t nowMs, bool playing, const Context&);

    // dBFS of a 16-bit amplitude, "silent" for 0, with one decimal.
    static std::string dbfs(double amplitude);

private:
    struct Channel {
        int peak { 0 };
        double sumSquares { 0 };
        double bassSquares { 0 };
        float low1 { 0 };
        float low2 { 0 };
    };
    Channel m_channel[2];
    int m_channels { 2 };
    float m_alpha { 0.0195f };
    uint64_t m_frames { 0 };
    uint64_t m_since { 0 };
    bool m_started { false };
};

} // namespace App
