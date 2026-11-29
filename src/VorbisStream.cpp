#include "VorbisStream.h"

#include <climits>

// stb_vorbis as shipped, built here with only its pushdata side and stereo at most.
#define STB_VORBIS_NO_PULLDATA_API
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_MAX_CHANNELS 2
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wunknown-warning-option"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#include "../vendor/stb_vorbis/stb_vorbis.c"
#pragma GCC diagnostic pop

namespace App {

VorbisStream::VorbisStream(size_t arenaBytes)
    : m_arena(arenaBytes)
    , m_pcm(kVorbisMaxFrames * kVorbisMaxChannels)
{
}

VorbisStream::~VorbisStream()
{
    if (m_vorbis)
        stb_vorbis_close(m_vorbis);
}

VorbisStream::Status VorbisStream::decode(const uint8_t* data, size_t size, size_t& used)
{
    used = 0;
    m_frames = 0;
    int length = size > INT_MAX ? INT_MAX : static_cast<int>(size);
    if (!m_vorbis) {
        stb_vorbis_alloc alloc { m_arena.data(), static_cast<int>(m_arena.size()) };
        int consumed = 0;
        int error = 0;
        m_vorbis = stb_vorbis_open_pushdata(data, length, &consumed, &error, &alloc);
        if (!m_vorbis) {
            m_error = error;
            return error == VORBIS_need_more_data ? Status::NeedMore : Status::Failed;
        }
        stb_vorbis_info info = stb_vorbis_get_info(m_vorbis);
        if (info.channels < 1 || info.channels > kVorbisMaxChannels || info.sample_rate < 8000 || info.sample_rate > 192000) {
            m_error = VORBIS_invalid_setup;
            stb_vorbis_close(m_vorbis);
            m_vorbis = nullptr;
            return Status::Failed;
        }
        m_rate = info.sample_rate;
        m_channels = info.channels;
        used = static_cast<size_t>(consumed);
        return Status::Took;
    }
    int channels = 0;
    int samples = 0;
    float** output = nullptr;
    int consumed = stb_vorbis_decode_frame_pushdata(m_vorbis, data, length, &channels, &output, &samples);
    int error = stb_vorbis_get_error(m_vorbis);
    if (error != VORBIS__no_error && error != VORBIS_need_more_data) {
        m_error = error;
        return Status::Failed;
    }
    if (consumed <= 0 && samples <= 0)
        return Status::NeedMore;
    used = static_cast<size_t>(consumed);
    if (samples > 0 && output && channels == m_channels) {
        size_t frames = static_cast<size_t>(samples) > kVorbisMaxFrames ? kVorbisMaxFrames : static_cast<size_t>(samples);
        float scale = 32767.0f * m_gain;
        int16_t* out = m_pcm.data();
        for (size_t i = 0; i < frames; ++i) {
            for (int c = 0; c < m_channels; ++c) {
                float value = output[c][i] * scale;
                if (value > 32767.0f) {
                    value = 32767.0f;
                    ++m_clipped;
                } else if (value < -32768.0f) {
                    value = -32768.0f;
                    ++m_clipped;
                }
                *out++ = static_cast<int16_t>(value);
            }
        }
        m_frames = frames;
    }
    return Status::Took;
}

void VorbisStream::flush()
{
    if (m_vorbis)
        stb_vorbis_flush_pushdata(m_vorbis);
}

int64_t VorbisStream::sampleOffset() const
{
    return m_vorbis ? stb_vorbis_get_sample_offset(m_vorbis) : -1;
}

} // namespace App
