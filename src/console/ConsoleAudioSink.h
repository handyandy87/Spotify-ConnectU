// AudioSink over Media::AudioOutput, the engine's AX voices to the TV and the GamePad at once.

#pragma once

#include "AudioOutput.h"
#include "AudioSink.h"
#include "audio/Output.h"

namespace App {

class ConsoleAudioSink : public AudioSink {
public:
    bool open(uint32_t sampleRate, uint32_t channels) override { return m_output.open(sampleRate, channels); }
    size_t space() override { return m_output.space(); }
    size_t queued() override { return m_output.queued(); }
    size_t write(const int16_t* samples, size_t frames) override { return m_output.write(samples, frames); }
    void play() override { m_output.play(); }
    void pause() override { m_output.pause(); }
    void setVolume(float volume) override { m_output.setVolume(volume); }
    uint64_t playedFrames() override { return m_output.played(); }
    unsigned underruns() override { return m_output.underruns(); }
    unsigned lateFrames() override
    {
        uint32_t now = Media::Audio::Output::micros();
        unsigned late = m_lateFrom ? Media::Audio::Output::frameGaps(m_lateFrom, now).count : 0;
        m_lateFrom = now ? now : 1;
        return late;
    }
    bool foreground() override { return Media::Audio::Voices::shared().foreground(); }
    void close() override { m_output.close(); }

private:
    Media::AudioOutput m_output;
    uint32_t m_lateFrom { 0 };
};

} // namespace App
