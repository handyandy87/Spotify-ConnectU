// An audio sink with a ring of a fixed size that the test drains, as the speakers would.

#pragma once

#include "AudioSink.h"

#include <vector>

namespace App {

class FakeAudioSink : public AudioSink {
public:
    explicit FakeAudioSink(size_t capacityFrames = 4800)
        : m_capacity(capacityFrames)
    {
    }

    bool open(uint32_t sampleRate, uint32_t channels) override
    {
        ++m_openTries;
        if (!sampleRate || !channels || m_failOpen)
            return false;
        m_rate = sampleRate;
        m_channels = channels;
        m_open = true;
        m_queuedFrames = 0;
        m_playedFrames = 0;
        ++m_opens;
        return true;
    }
    size_t space() override { return m_open ? m_capacity - m_queuedFrames : 0; }
    size_t queued() override { return m_queuedFrames; }
    size_t write(const int16_t* samples, size_t frames) override
    {
        if (!m_open)
            return 0;
        size_t taken = frames < space() ? frames : space();
        if (m_keep)
            m_samples.insert(m_samples.end(), samples, samples + taken * m_channels);
        m_queuedFrames += taken;
        m_writtenFrames += taken;
        return taken;
    }
    void play() override { m_playing = true; }
    void pause() override { m_playing = false; }
    void setVolume(float volume) override { m_volume = volume; }
    uint64_t playedFrames() override { return m_playedFrames; }
    bool foreground() override { return m_foreground; }
    void close() override { m_open = false; }

    // The speakers take this many frames, when it's playing.
    void drain(size_t frames)
    {
        if (!m_playing)
            return;
        size_t taken = frames < m_queuedFrames ? frames : m_queuedFrames;
        m_queuedFrames -= taken;
        m_playedFrames += taken;
    }
    bool playing() const { return m_playing; }
    float volume() const { return m_volume; }
    uint64_t writtenFrames() const { return m_writtenFrames; }
    const std::vector<int16_t>& samples() const { return m_samples; }
    // Long runs keep no samples.
    void keepSamples(bool keep) { m_keep = keep; }
    void clearSamples() { m_samples.clear(); }
    void setForeground(bool foreground) { m_foreground = foreground; }
    bool isOpen() const { return m_open; }
    uint32_t rate() const { return m_rate; }
    uint32_t channels() const { return m_channels; }
    int opens() const { return m_opens; }
    int openTries() const { return m_openTries; }
    void setFailOpen(bool fail) { m_failOpen = fail; }

private:
    size_t m_capacity;
    size_t m_queuedFrames { 0 };
    uint64_t m_writtenFrames { 0 };
    uint64_t m_playedFrames { 0 };
    uint32_t m_rate { 0 };
    uint32_t m_channels { 0 };
    float m_volume { 1 };
    bool m_open { false };
    bool m_failOpen { false };
    int m_openTries { 0 };
    bool m_playing { false };
    bool m_keep { true };
    bool m_foreground { true };
    int m_opens { 0 };
    std::vector<int16_t> m_samples;
};

} // namespace App
