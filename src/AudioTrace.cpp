#include "AudioTrace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace App {

void AudioTrace::begin(uint32_t sampleRate, int channels)
{
    m_channels = channels < 1 ? 1 : channels;
    float rate = sampleRate ? static_cast<float>(sampleRate) : 48000.0f;
    m_alpha = 1.0f - std::exp(-2.0f * 3.14159265f * kBassHz / rate);
    for (auto& channel : m_channel)
        channel.low1 = channel.low2 = 0;
}

void AudioTrace::add(const int16_t* samples, size_t frames)
{
    size_t stride = static_cast<size_t>(m_channels);
    for (size_t i = 0; i < frames; ++i) {
        for (int c = 0; c < 2; ++c) {
            // A mono stream counts as both sides.
            float value = samples[i * stride + static_cast<size_t>(c < m_channels ? c : 0)];
            Channel& channel = m_channel[c];
            int magnitude = static_cast<int>(std::fabs(value));
            channel.peak = std::max(channel.peak, magnitude);
            channel.sumSquares += static_cast<double>(value) * value;
            channel.low1 += m_alpha * (value - channel.low1);
            channel.low2 += m_alpha * (channel.low1 - channel.low2);
            channel.bassSquares += static_cast<double>(channel.low2) * channel.low2;
        }
    }
    m_frames += frames;
}

std::string AudioTrace::dbfs(double amplitude)
{
    if (amplitude < 0.5)
        return "silent";
    char text[24];
    snprintf(text, sizeof(text), "%.1f", 20.0 * std::log10(amplitude / 32768.0));
    return text;
}

std::string AudioTrace::take(uint64_t nowMs, bool playing, const Context& context)
{
    double seconds = m_started ? static_cast<double>(nowMs - m_since) / 1000.0 : 0;
    uint64_t frames = m_frames;
    std::string line;
    if (frames || playing) {
        char head[40];
        snprintf(head, sizeof(head), "audio: trace %.1f s: ", seconds);
        line = std::string(head) + std::to_string(frames) + " frames fed";
        static const char* const names[2] = { "L", "R" };
        for (int c = 0; c < 2; ++c) {
            const Channel& channel = m_channel[c];
            double n = frames ? static_cast<double>(frames) : 1;
            line += std::string(", ") + names[c] + " peak " + dbfs(channel.peak) + " rms " + dbfs(std::sqrt(channel.sumSquares / n))
                + " bass " + dbfs(std::sqrt(channel.bassSquares / n));
        }
        char tail[200];
        snprintf(tail, sizeof(tail), " dBFS, clipped %llu, gain %.3f, AX ring %u frames, decoded waiting %u, late AX frames %u, underruns %u",
            static_cast<unsigned long long>(context.clipped), static_cast<double>(context.gain), static_cast<unsigned>(context.sinkQueued),
            static_cast<unsigned>(context.decodedWaiting), context.lateFrames, context.underruns);
        line += tail;
    }
    for (auto& channel : m_channel) {
        channel.peak = 0;
        channel.sumSquares = channel.bassSquares = 0;
    }
    m_frames = 0;
    m_since = nowMs;
    m_started = true;
    return line;
}

} // namespace App
