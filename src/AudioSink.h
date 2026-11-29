// Decoded audio going out: 16-bit interleaved PCM, with Media::AudioOutput behind it on the console.
// Nothing here writes audio to storage. One thread makes every call.

#pragma once

#include <cstddef>
#include <cstdint>

namespace App {

class AudioSink {
public:
    virtual ~AudioSink() = default;
    // At a rate other than 48 kHz the console's voices resample it.
    virtual bool open(uint32_t sampleRate, uint32_t channels) = 0;
    // Frames the sink takes now, a frame being one sample for each channel.
    virtual size_t space() = 0;
    // Frames written that haven't played.
    virtual size_t queued() = 0;
    // Frames taken, which can be fewer than offered.
    virtual size_t write(const int16_t* samples, size_t frames) = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    // 0 to 1.
    virtual void setVolume(float volume) = 0;
    // Frames that reached the speakers since open(), the clock the track position is read from.
    virtual uint64_t playedFrames() = 0;
    // Times playing caught up with writing since open().
    virtual unsigned underruns() { return 0; }
    // AX frames that came late since the last call, 0 where the sink has no frame watch.
    virtual unsigned lateFrames() { return 0; }
    // False while the HOME menu has the audio, which stops every voice.
    virtual bool foreground() { return true; }
    virtual void close() = 0;
};

} // namespace App
