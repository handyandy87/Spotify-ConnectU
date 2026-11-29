#include "AudioPlayer.h"

#include "AudioTrace.h"

#include "AudioDecrypt.h"
#include "ConnectProto.h"
#include "OggPages.h"
#include "Protobuf.h"
#include "Spclient.h"
#include "TrackFiles.h"
#include "VorbisStream.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace App {

namespace {

// Frames the audio side moves into the sink at a time.
constexpr size_t kFeedFrames = 4096;
// Frames the decoder holds that the ring hasn't taken yet.
constexpr size_t kPendingFrames = 16384;
// Silence after the last track's end, so the voice doesn't wrap into old samples.
constexpr size_t kPadFrames = 4096;
// The longest the Vorbis header pages can be, all inside the first chunk.
constexpr size_t kMaxHeaderBytes = kChunkBytes;
// How much of the window's front goes before it's compacted.
constexpr size_t kCompactBytes = 64 * 1024;
// How long an idle loop sleeps while nothing is meant to play.
constexpr uint32_t kPausedSleepMs = 20;
constexpr uint64_t kSinkRetryMs = 500;
// Failed opens in a row before failure() says NoAudioOutput.
constexpr int kSinkFailuresReported = 4;
// A load of the preloaded track takes over the ring as it is when no more than this much of the
// track before is left to play; with more left it is a skip, and the ring starts again.
constexpr uint64_t kTakeOverMs = 500;
constexpr size_t kHistory = 64;

uint64_t bytesPerSecond(int kbps)
{
    return static_cast<uint64_t>(kbps) * 125;
}

uint32_t readLe32(const uint8_t* data)
{
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
}

// bytes a-b/total, with nothing else.
bool parseContentRange(const std::string& text, uint64_t& first, uint64_t& last, uint64_t& total)
{
    if (text.compare(0, 6, "bytes ") != 0)
        return false;
    uint64_t values[3] = { };
    const char separators[3] = { '-', '/', '\0' };
    size_t at = 6;
    for (int part = 0; part < 3; ++part) {
        size_t digits = 0;
        uint64_t value = 0;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9' && digits < 15) {
            value = value * 10 + static_cast<uint64_t>(text[at] - '0');
            ++at;
            ++digits;
        }
        if (!digits)
            return false;
        values[part] = value;
        if (part < 2) {
            if (at >= text.size() || text[at] != separators[part])
                return false;
            ++at;
        }
    }
    if (at != text.size())
        return false;
    first = values[0];
    last = values[1];
    total = values[2];
    return first <= last && last < total;
}

} // namespace

struct AudioPlayer::Stream {
    enum class Stage { Metadata, Resolving, Streaming, Failed };

    int id { 0 };
    std::string uri;
    int64_t durationMs { 0 };
    bool head { false };
    Stage stage { Stage::Metadata };
    PlayerFailure failure;

    // The network side's own.
    PlayableTrack track;
    AudioFileRef file;
    uint32_t keyHandle { 0 };
    bool keyDone { false };
    std::unique_ptr<AudioDecrypt> decrypt;
    std::vector<std::string> urls;
    size_t urlAt { 0 };
    bool storageDone { false };
    int resolves { 0 };
    int tries { 0 };
    uint64_t retryAt { 0 };
    // Until when the metadata step waits for the login's country, and whether the key had its second go.
    uint64_t countryWaitUntil { 0 };
    bool keyRetried { false };
    int64_t pendingSeekMs { -1 };
    int64_t seekTarget { 0 };
    uint64_t loOffset { 0 };
    int64_t loGranule { 0 };
    uint64_t hiOffset { 0 };
    int64_t hiGranule { 0 };
    int probes { 0 };
    uint64_t loadedAt { 0 };
    uint64_t lastLogAt { 0 };
    bool endReported { false };
    TrackStats stats;

    // Shared with the decode side, under the lock.
    bool seeking { false };
    uint64_t fileSize { 0 };
    std::vector<uint8_t> window;
    size_t capacity { 0 };
    uint64_t windowStart { 0 };
    uint64_t taken { 0 };
    std::vector<uint8_t> headers;
    uint64_t audioStart { 0 };
    bool headDone { false };
    uint32_t rate { 0 };
    int channels { 0 };
    float gain { 1 };
    int generation { 0 };
    uint64_t startOffset { 0 };
    int64_t startSample { 0 };
    bool ready { false };
    bool decodedAll { false };
    // Pages read so far, and where a read from the start got to without a jump.
    uint64_t scanAt { 0 };
    bool scanBroken { false };
    uint64_t contiguousEnd { 0 };
    int64_t contiguousGranule { 0 };
    std::vector<std::pair<uint64_t, int64_t>> index;
    size_t decodeBytes { 0 };

    // The decode side's own.
    struct Decode {
        int generation { -1 };
        std::unique_ptr<VorbisStream> vorbis;
        std::vector<uint8_t> input;
        size_t start { 0 };
        size_t end { 0 };
        bool positioned { true };
        int64_t discardUntil { 0 };
        int64_t next { 0 };
        std::vector<int16_t> pending;
        size_t pendingFrames { 0 };
        size_t pendingAt { 0 };
        int64_t pendingSample { 0 };
        bool done { false };
        bool failed { false };
        bool segmentOpen { false };
        // Clips this decoder had counted at the last pass, for the trace.
        uint64_t clipsSeen { 0 };
    } decode;
};

AudioPlayer::AudioPlayer(Parts parts, AudioPlayerOptions options, std::function<void(const std::string&)> log)
    : m_parts(parts)
    , m_options(options)
    , m_log(std::move(log))
    , m_keys(parts.clock, [this](uint8_t cmd, const std::vector<uint8_t>& payload) { return m_link.send && m_link.send(cmd, payload); })
{
    m_options.bufferSeconds = std::min(std::max(m_options.bufferSeconds, 5), 60);
    m_options.startLeadMs = std::min(std::max(m_options.startLeadMs, 200), 10000);
    m_ring.resize(kPcmRingFrames * kVorbisMaxChannels);
    m_feed.resize((kFeedFrames > kPadFrames ? kFeedFrames : kPadFrames) * kVorbisMaxChannels);
    m_keys.setLog(m_log);
}

// The loops use this object, so it goes only once both are out.
AudioPlayer::~AudioPlayer()
{
    stopThreads();
    while (m_threads > 0)
        m_parts.clock.sleepMs(5);
}

void AudioPlayer::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

void AudioPlayer::link(const PlayerLink& link)
{
    m_link = link;
}

void AudioPlayer::packet(uint8_t cmd, const std::vector<uint8_t>& payload)
{
    m_keys.packet(cmd, payload);
}

size_t AudioPlayer::memoryBudget(int bitrate, int bufferSeconds)
{
    bufferSeconds = std::min(std::max(bufferSeconds, 5), 60);
    size_t perSecond = static_cast<size_t>(bytesPerSecond(bitrate));
    size_t window = perSecond * static_cast<size_t>(bufferSeconds) + kChunkBytes;
    size_t head = perSecond * static_cast<size_t>(std::min(bufferSeconds, kNextHeadSeconds)) + kChunkBytes;
    size_t decodeSide = kVorbisArenaBytes + kDecodeInputBytes + kPendingFrames * kVorbisMaxChannels * sizeof(int16_t);
    size_t ring = kPcmRingFrames * kVorbisMaxChannels * sizeof(int16_t);
    size_t feed = std::max(kFeedFrames, kPadFrames) * kVorbisMaxChannels * sizeof(int16_t);
    return window + head + 2 * kMaxHeaderBytes + decodeSide + ring + feed;
}

void AudioPlayer::account()
{
    size_t total = m_ring.capacity() * sizeof(int16_t) + m_feed.capacity() * sizeof(int16_t);
    for (auto* stream : { m_current.get(), m_next.get() }) {
        if (stream)
            total += stream->window.capacity() + stream->headers.capacity() + stream->decodeBytes;
    }
    if (total > m_memoryPeak)
        m_memoryPeak = total;
}

size_t AudioPlayer::memoryInUse()
{
    std::lock_guard<std::mutex> locker(m_lock);
    size_t before = m_memoryPeak;
    m_memoryPeak = 0;
    account();
    size_t now = m_memoryPeak;
    m_memoryPeak = std::max(before, now);
    return now;
}

size_t AudioPlayer::memoryPeak()
{
    std::lock_guard<std::mutex> locker(m_lock);
    account();
    return m_memoryPeak;
}

std::shared_ptr<AudioPlayer::Stream> AudioPlayer::makeStream(const std::string& uri, int64_t durationMs, bool head)
{
    auto stream = std::make_shared<Stream>();
    stream->id = m_nextId++;
    stream->uri = uri;
    stream->durationMs = durationMs;
    stream->head = head;
    stream->loadedAt = m_parts.clock.monotonicMs();
    stream->stats.load = ++m_loads;
    uint64_t perSecond = bytesPerSecond(m_options.bitrate);
    int seconds = head ? std::min(m_options.bufferSeconds, kNextHeadSeconds) : m_options.bufferSeconds;
    stream->capacity = static_cast<size_t>(perSecond * static_cast<uint64_t>(seconds)) + kChunkBytes;
    stream->window.reserve(stream->capacity);
    uint8_t gid[16];
    if (!gidFromUri(uri, gid)) {
        // Only tracks play; anything else fails at once.
        stream->stage = Stream::Stage::Failed;
        stream->failure.kind = PlayerFailure::Kind::Unavailable;
        stream->stats.outcome = "not a track";
    }
    return stream;
}

void AudioPlayer::retire(std::shared_ptr<Stream>& stream, const char* outcome)
{
    if (!stream)
        return;
    if (stream->keyHandle && !stream->keyDone)
        m_keys.cancel(stream->keyHandle);
    if (stream->stats.outcome.empty())
        stream->stats.outcome = outcome;
    stream->stats.failure = stream->failure;
    m_history.push_back(stream->stats);
    if (m_history.size() > kHistory)
        m_history.erase(m_history.begin());
    stream.reset();
}

void AudioPlayer::flushRing()
{
    m_pcmWritten = 0;
    m_pcmRead = 0;
    m_ringRate = 0;
    m_ringChannels = 0;
    m_segments.clear();
    m_padded = false;
    m_flushSink = true;
    m_played = 0;
    m_sinkPlaying = false;
}

void AudioPlayer::growWindow(Stream& stream)
{
    if (!stream.head)
        return;
    stream.head = false;
    stream.capacity = static_cast<size_t>(bytesPerSecond(m_options.bitrate) * static_cast<uint64_t>(m_options.bufferSeconds)) + kChunkBytes;
    stream.window.reserve(stream.capacity);
}

void AudioPlayer::load(const std::string& uri, int64_t durationMs, int64_t positionMs, bool play)
{
    std::lock_guard<std::mutex> locker(m_lock);
    m_ended = false;
    m_wantPlay = play;
    m_sinkFailures = 0;
    if (positionMs < 0)
        positionMs = 0;
    // The next track already took over, or is about to, with no gap.
    if (m_promoted && m_current && m_current->uri == uri && positionMs == 0) {
        m_promoted = false;
        return;
    }
    m_promoted = false;
    if (m_next && m_next->uri == uri && positionMs == 0) {
        for (auto& segment : m_segments) {
            if (segment.stream == m_next->id && segment.generation == m_next->generation) {
                if (segment.startFrame > m_played + m_ringRate * kTakeOverMs / 1000)
                    break;
                retire(m_current, "skipped");
                m_current = std::move(m_next);
                growWindow(*m_current);
                log("player: load " + std::to_string(m_current->stats.load) + " takes over from the preloaded track");
                return;
            }
        }
    }
    retire(m_current, "replaced");
    if (m_next && m_next->uri == uri) {
        m_current = std::move(m_next);
        growWindow(*m_current);
        log("player: load " + std::to_string(m_current->stats.load) + " from the preloaded track");
    } else {
        retire(m_next, "not played");
        m_current = makeStream(uri, durationMs, false);
        log("player: load " + std::to_string(m_current->stats.load) + ", " + std::to_string(durationMs) + " ms, at "
            + std::to_string(positionMs) + " ms");
    }
    if (durationMs > 0)
        m_current->durationMs = durationMs;
    flushRing();
    if (positionMs > 0 || m_current->decode.generation >= 0)
        beginSeek(*m_current, positionMs);
}

void AudioPlayer::play()
{
    std::lock_guard<std::mutex> locker(m_lock);
    m_wantPlay = m_current != nullptr;
}

void AudioPlayer::pause()
{
    std::lock_guard<std::mutex> locker(m_lock);
    m_wantPlay = false;
}

void AudioPlayer::seek(int64_t positionMs)
{
    std::lock_guard<std::mutex> locker(m_lock);
    if (!m_current || m_current->stage == Stream::Stage::Failed)
        return;
    if (positionMs < 0)
        positionMs = 0;
    if (m_current->durationMs > 0 && positionMs > m_current->durationMs)
        positionMs = m_current->durationMs;
    m_ended = false;
    m_promoted = false;
    retire(m_next, "not played");
    flushRing();
    ++m_current->stats.seeks;
    beginSeek(*m_current, positionMs);
}

void AudioPlayer::stop()
{
    std::lock_guard<std::mutex> locker(m_lock);
    retire(m_current, "stopped");
    retire(m_next, "not played");
    flushRing();
    m_wantPlay = false;
    m_ended = false;
    m_promoted = false;
}

int64_t AudioPlayer::position()
{
    std::lock_guard<std::mutex> locker(m_lock);
    if (!m_current)
        return 0;
    const Stream& stream = *m_current;
    int64_t at = -1;
    for (auto& segment : m_segments) {
        if (segment.stream == stream.id && segment.generation == stream.generation && m_played >= segment.startFrame && m_ringRate)
            at = (segment.startSample + static_cast<int64_t>(m_played - segment.startFrame)) * 1000 / m_ringRate;
    }
    if (at < 0)
        at = stream.rate ? stream.startSample * 1000 / stream.rate : 0;
    if (stream.pendingSeekMs >= 0)
        at = stream.pendingSeekMs;
    if (stream.seeking && stream.rate)
        at = stream.seekTarget * 1000 / stream.rate;
    if (stream.durationMs > 0 && at > stream.durationMs)
        at = stream.durationMs;
    return at;
}

bool AudioPlayer::ended()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_ended;
}

void AudioPlayer::preload(const std::string& uri, int64_t durationMs)
{
    std::lock_guard<std::mutex> locker(m_lock);
    if (!m_current || uri.empty() || m_promoted)
        return;
    if (m_next && m_next->uri == uri)
        return;
    retire(m_next, "not played");
    m_next = makeStream(uri, durationMs, true);
    log("player: preloading load " + std::to_string(m_next->stats.load));
}

PlayerFailure AudioPlayer::failure()
{
    if (m_down) {
        PlayerFailure down;
        down.kind = PlayerFailure::Kind::PlayerDown;
        return down;
    }
    std::lock_guard<std::mutex> locker(m_lock);
    if (m_current && m_current->failure.kind == PlayerFailure::Kind::None && m_sinkFailures >= kSinkFailuresReported) {
        PlayerFailure silent;
        silent.kind = PlayerFailure::Kind::NoAudioOutput;
        return silent;
    }
    return m_current ? m_current->failure : PlayerFailure();
}

bool AudioPlayer::buffering()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_current && m_wantPlay && !m_sinkPlaying && !m_ended && m_current->stage != Stream::Stage::Failed && !m_homeAway;
}

int AudioPlayer::foregroundChange()
{
    std::lock_guard<std::mutex> locker(m_lock);
    int event = m_homeEvent;
    m_homeEvent = 0;
    return event;
}

std::vector<TrackStats> AudioPlayer::history()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_history;
}

TrackStats AudioPlayer::current()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_current ? m_current->stats : TrackStats();
}

unsigned AudioPlayer::underruns()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_underruns + m_sinkUnderruns;
}

uint64_t AudioPlayer::clipped()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_clipped;
}

void AudioPlayer::fail(Stream& stream, PlayerFailure::Kind kind, uint16_t code)
{
    if (stream.stage == Stream::Stage::Failed)
        return;
    stream.stage = Stream::Stage::Failed;
    stream.failure.kind = kind;
    stream.failure.code = code;
    char line[128];
    snprintf(line, sizeof(line), "player: load %d can't play: %s, code 0x%04x", stream.stats.load, playerFailureName(kind), code);
    stream.stats.outcome = playerFailureName(kind);
    log(line);
}

// The network side.

void AudioPlayer::step()
{
    m_keys.step();
    std::shared_ptr<Stream> current;
    std::shared_ptr<Stream> next;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        current = m_current;
        next = m_next;
    }
    bool http = false;
    if (current)
        advance(*current, http);
    // The next track waits until this one has its key and its first bytes.
    if (next && current && current->stage == Stream::Stage::Streaming && current->headDone)
        advance(*next, http);
    std::lock_guard<std::mutex> locker(m_lock);
    checkEnd();
    account();
}

void AudioPlayer::advance(Stream& stream, bool& http)
{
    uint64_t now = m_parts.clock.monotonicMs();
    switch (stream.stage) {
    case Stream::Stage::Failed:
        return;
    case Stream::Stage::Metadata:
        if (http || !m_link.spclient || now < stream.retryAt)
            return;
        if (waitForCountry(stream, now))
            return;
        http = true;
        if (resolveTrack(stream)) {
            std::lock_guard<std::mutex> locker(m_lock);
            stream.stage = Stream::Stage::Resolving;
            stream.tries = 0;
        }
        return;
    case Stream::Stage::Resolving: {
        if (!stream.keyHandle && !stream.keyDone) {
            stream.keyHandle = m_keys.request(stream.file.id, stream.track.gid.data());
            log("player: load " + std::to_string(stream.stats.load) + " asks for its key");
        }
        if (!stream.storageDone && !http && now >= stream.retryAt) {
            http = true;
            resolveStorage(stream);
        }
        KeyResult key;
        if (!stream.keyDone && stream.keyHandle && m_keys.result(stream.keyHandle, key)) {
            stream.keyDone = true;
            stream.keyHandle = 0;
            stream.stats.keyAttempts = key.attempts;
            stream.stats.keyCode = key.code;
            stream.stats.keyMs = key.elapsedMs;
            char line[160];
            snprintf(line, sizeof(line), "player: load %d key %s after %u ms, %d tries, last code 0x%04x", stream.stats.load,
                keyOutcomeName(key.outcome), key.elapsedMs, key.attempts, key.code);
            log(line);
            if (key.outcome == KeyOutcome::Timeout && !stream.keyRetried) {
                stream.keyRetried = true;
                stream.keyDone = false;
                stream.keyHandle = m_keys.request(stream.file.id, stream.track.gid.data());
                log("player: load " + std::to_string(stream.stats.load) + " asks for its key again after the timeout");
                return;
            }
            if (key.outcome == KeyOutcome::Key) {
                auto decrypt = std::make_unique<AudioDecrypt>(key.key);
                memset(key.key, 0, sizeof(key.key));
                std::lock_guard<std::mutex> locker(m_lock);
                stream.decrypt = std::move(decrypt);
            } else {
                std::lock_guard<std::mutex> locker(m_lock);
                fail(stream, key.outcome == KeyOutcome::Refused ? PlayerFailure::Kind::KeyRefused
                        : key.outcome == KeyOutcome::Timeout   ? PlayerFailure::Kind::KeyTimeout
                                                               : PlayerFailure::Kind::KeyBadAnswer,
                    key.code);
                return;
            }
        }
        if (stream.keyDone && stream.storageDone && stream.decrypt && stream.stage == Stream::Stage::Resolving) {
            std::lock_guard<std::mutex> locker(m_lock);
            stream.stage = Stream::Stage::Streaming;
        }
        return;
    }
    case Stream::Stage::Streaming:
        break;
    }
    if (stream.seeking) {
        if (!http && now >= stream.retryAt) {
            http = true;
            probe(stream);
        }
        return;
    }
    bool room = false;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        // What the decoder took, and what the page scan has read, can go.
        uint64_t keepFrom = std::min(stream.taken, stream.scanAt);
        if (keepFrom > stream.windowStart) {
            size_t drop = static_cast<size_t>(std::min<uint64_t>(keepFrom - stream.windowStart, stream.window.size()));
            // The move runs under the lock the audio thread takes, so it waits for a chunk's worth
            // unless the window needs the room.
            if (drop >= kCompactBytes || stream.window.size() + kChunkBytes > stream.capacity || drop == stream.window.size()) {
                stream.window.erase(stream.window.begin(), stream.window.begin() + static_cast<long>(drop));
                stream.windowStart += drop;
            }
        }
        if (stream.decodedAll && stream.window.empty() && stream.window.capacity())
            std::vector<uint8_t>().swap(stream.window);
        uint64_t end = stream.windowStart + stream.window.size();
        room = (!stream.fileSize || end < stream.fileSize) && stream.window.size() + kChunkBytes <= stream.capacity;
        if (!room && stream.fileSize && end >= stream.fileSize)
            stream.ready = true;
    }
    if (room && !http && now >= stream.retryAt) {
        http = true;
        fetchChunk(stream);
    }
    if (now >= stream.lastLogAt + 10000 && stream.stats.chunks) {
        stream.lastLogAt = now;
        std::lock_guard<std::mutex> locker(m_lock);
        uint64_t ahead = stream.windowStart + stream.window.size() - std::min(stream.taken, stream.windowStart + stream.window.size());
        char line[192];
        snprintf(line, sizeof(line), "player: load %d has %llu bytes in %d chunks, %u KB/s, %llu bytes ahead of the decoder, %d retries",
            stream.stats.load, static_cast<unsigned long long>(stream.stats.bytes), stream.stats.chunks,
            stream.stats.fetchMs ? static_cast<unsigned>(stream.stats.bytes / stream.stats.fetchMs) : 0,
            static_cast<unsigned long long>(ahead), stream.stats.retries);
        log(line);
    }
}

bool AudioPlayer::waitForCountry(Stream& stream, uint64_t now)
{
    if (!m_link.country || !m_link.country().empty())
        return false;
    if (!stream.countryWaitUntil) {
        stream.countryWaitUntil = now + kCountryWaitMs;
        log("player: load " + std::to_string(stream.stats.load) + " waits up to " + std::to_string(kCountryWaitMs / 1000)
            + " s for the country code");
    }
    if (now < stream.countryWaitUntil) {
        stream.retryAt = now + 100;
        return true;
    }
    if (stream.countryWaitUntil != 1) {
        stream.countryWaitUntil = 1;
        log("player: load " + std::to_string(stream.stats.load) + " goes on with no country code, country rules left out");
    }
    return false;
}

bool AudioPlayer::resolveTrack(Stream& stream)
{
    uint64_t started = m_parts.clock.monotonicMs();
    SpclientResult result = m_link.spclient->extendedMetadata({ stream.uri });
    PlayableTrack track;
    bool found = result.ok()
        && findPlayableTrack(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), stream.uri, track);
    if (!found) {
        log("player: load " + std::to_string(stream.stats.load) + " metadata answered " + std::to_string(result.status) + ", "
            + std::to_string(result.body.size()) + " bytes, no track in it");
        if (++stream.tries >= kChunkTries) {
            std::lock_guard<std::mutex> locker(m_lock);
            fail(stream, PlayerFailure::Kind::Network);
        } else
            stream.retryAt = m_parts.clock.monotonicMs() + (kChunkBackoffMs << (stream.tries - 1));
        return false;
    }
    std::string country = m_link.country ? m_link.country() : std::string();
    std::string catalogue = m_link.catalogue ? m_link.catalogue() : std::string();
    PlayableTrack chosen;
    bool alternative = false;
    std::string why;
    Availability availability = choosePlayable(track, country, catalogue, static_cast<int64_t>(m_parts.clock.unixMs() / 1000),
        m_options.bitrate, chosen, alternative, &why);
    stream.stats.metadataMs = static_cast<uint32_t>(m_parts.clock.monotonicMs() - started);
    if (availability != Availability::Playable) {
        log("player: load " + std::to_string(stream.stats.load) + " isn't playable: " + availabilityName(availability) + ", "
            + std::to_string(track.alternatives.size()) + " alternatives, " + std::to_string(track.files.size()) + " files"
            + (why.empty() ? "" : ", " + why));
        std::lock_guard<std::mutex> locker(m_lock);
        fail(stream, availability == Availability::NoOggFile ? PlayerFailure::Kind::NoFile : PlayerFailure::Kind::Unavailable);
        return false;
    }
    stream.track = chosen;
    stream.file = *pickFile(chosen, m_options.bitrate);
    stream.stats.kbps = formatKbps(stream.file.format);
    stream.stats.alternative = alternative;
    if (stream.durationMs <= 0)
        stream.durationMs = chosen.durationMs;
    log("player: load " + std::to_string(stream.stats.load) + " metadata in " + std::to_string(stream.stats.metadataMs) + " ms, "
        + std::to_string(stream.stats.kbps) + " kbit/s Ogg Vorbis of " + std::to_string(chosen.files.size()) + " files"
        + (alternative ? ", an alternative" : "") + (why.empty() ? "" : ", " + why));
    return true;
}

bool AudioPlayer::resolveStorage(Stream& stream)
{
    uint64_t started = m_parts.clock.monotonicMs();
    std::string hex = hexString(stream.file.id, sizeof(stream.file.id));
    const std::string paths[2] = {
        "/storage-resolve/v2/files/audio/interactive/" + std::to_string(stream.file.format) + "/" + hex,
        "/storage-resolve/files/audio/interactive/" + hex,
    };
    for (int version = 0; version < 2; ++version) {
        SpclientResult result = m_link.spclient->request("GET", paths[version], "", "", { { "Accept", "application/x-protobuf" } });
        const char* name = version ? "v1" : "v2";
        if (!result.ok()) {
            log(std::string("player: storage-resolve ") + name + " answered " + std::to_string(result.status));
            continue;
        }
        uint64_t kind = 0;
        std::vector<std::string> urls;
        ProtoReader reader(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size());
        ProtoField field;
        while (reader.next(field)) {
            if (field.number == 1 && field.wireType == 0)
                kind = field.value;
            else if (field.number == 2 && field.wireType == 2 && urls.size() < kMaxCdnUrls && field.size <= kMaxUrlBytes) {
                std::string url = protoText(field);
                if (url.compare(0, 8, "https://") == 0)
                    urls.push_back(url);
            }
        }
        log(std::string("player: storage-resolve ") + name + " answered " + std::to_string(result.status) + ", kind "
            + std::to_string(kind) + ", " + std::to_string(urls.size()) + " urls");
        if (reader.failed())
            continue;
        if (kind == 3) {
            std::lock_guard<std::mutex> locker(m_lock);
            fail(stream, PlayerFailure::Kind::Unavailable);
            return false;
        }
        if (kind != 0 || urls.empty())
            continue;
        stream.urls = urls;
        stream.urlAt = 0;
        stream.storageDone = true;
        stream.tries = 0;
        ++stream.resolves;
        stream.stats.storageMs = static_cast<uint32_t>(m_parts.clock.monotonicMs() - started);
        return true;
    }
    if (++stream.tries >= kChunkTries) {
        std::lock_guard<std::mutex> locker(m_lock);
        fail(stream, PlayerFailure::Kind::Network);
    } else
        stream.retryAt = m_parts.clock.monotonicMs() + (kChunkBackoffMs << (stream.tries - 1));
    return false;
}

bool AudioPlayer::fetchRange(Stream& stream, uint64_t first, uint64_t last, std::string& body, uint64_t& total, int& status)
{
    status = 0;
    if (stream.urlAt >= stream.urls.size())
        return false;
    HttpClientRequest request;
    request.url = stream.urls[stream.urlAt];
    request.rangeFirst = first;
    request.rangeLast = last;
    request.timeoutMs = kCdnTimeoutMs;
    HttpClientResponse response;
    bool answered = m_parts.cdn.perform(request, response);
    status = response.status;
    if (!answered || response.status != 206) {
        log("player: CDN url " + std::to_string(stream.urlAt + 1) + " answered " + std::to_string(response.status) + " to "
            + std::to_string(last - first + 1) + " bytes" + (answered ? "" : ", no answer"));
        return false;
    }
    std::string range;
    for (auto& header : response.headers) {
        if (header.first.size() == 13 && strncasecmp(header.first.c_str(), "Content-Range", 13) == 0)
            range = header.second;
    }
    uint64_t gotFirst = 0, gotLast = 0;
    if (!parseContentRange(range, gotFirst, gotLast, total) || gotFirst != first || gotLast > last
        || response.body.size() != gotLast - gotFirst + 1 || total > kMaxFileBytes || (stream.fileSize && total != stream.fileSize)) {
        log("player: CDN range that doesn't match the request, " + std::to_string(response.body.size()) + " bytes");
        status = -1;
        return false;
    }
    body = std::move(response.body);
    return true;
}

void AudioPlayer::cdnFailed(Stream& stream, int status)
{
    ++stream.stats.retries;
    bool nextUrl = status == 403 || status == 404 || status == 410;
    if (!nextUrl && ++stream.tries < kChunkTries) {
        stream.retryAt = m_parts.clock.monotonicMs() + (kChunkBackoffMs << (stream.tries - 1));
        return;
    }
    stream.tries = 0;
    stream.retryAt = m_parts.clock.monotonicMs() + kChunkBackoffMs;
    if (++stream.urlAt < stream.urls.size()) {
        log("player: load " + std::to_string(stream.stats.load) + " moves to CDN url " + std::to_string(stream.urlAt + 1));
        return;
    }
    std::lock_guard<std::mutex> locker(m_lock);
    if (stream.resolves < kStorageResolves) {
        log("player: load " + std::to_string(stream.stats.load) + " ran out of CDN urls, asking storage-resolve again");
        stream.storageDone = false;
        stream.stage = Stream::Stage::Resolving;
        return;
    }
    fail(stream, PlayerFailure::Kind::Network);
}

void AudioPlayer::fetchChunk(Stream& stream)
{
    uint64_t first;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        first = stream.windowStart + stream.window.size();
    }
    uint64_t last = first + kChunkBytes - 1;
    if (stream.fileSize)
        last = std::min(last, stream.fileSize - 1);
    if (stream.fileSize && first >= stream.fileSize)
        return;
    uint64_t started = m_parts.clock.monotonicMs();
    std::string body;
    uint64_t total = 0;
    int status = 0;
    if (!fetchRange(stream, first, last, body, total, status)) {
        cdnFailed(stream, status);
        return;
    }
    uint32_t took = static_cast<uint32_t>(m_parts.clock.monotonicMs() - started);
    stream.tries = 0;
    stream.decrypt->apply(first, reinterpret_cast<uint8_t*>(&body[0]), body.size());
    stream.stats.bytes += body.size();
    stream.stats.fetchMs += took ? took : 1;
    ++stream.stats.chunks;
    if (stream.stats.chunks == 1) {
        stream.stats.firstChunkMs = static_cast<uint32_t>(m_parts.clock.monotonicMs() - stream.loadedAt);
        log("player: load " + std::to_string(stream.stats.load) + " first chunk " + std::to_string(body.size()) + " bytes in "
            + std::to_string(took) + " ms, " + std::to_string(stream.stats.firstChunkMs) + " ms after the load, file "
            + std::to_string(total) + " bytes");
    }
    std::lock_guard<std::mutex> locker(m_lock);
    if (!stream.fileSize)
        stream.fileSize = total;
    if (!stream.headDone && first == 0) {
        if (!takeHead(stream, reinterpret_cast<const uint8_t*>(body.data()), body.size()))
            return;
    }
    size_t take = std::min(body.size(), stream.capacity - std::min(stream.capacity, stream.window.size()));
    stream.window.insert(stream.window.end(), body.begin(), body.begin() + static_cast<long>(take));
    scanPages(stream);
    uint64_t end = stream.windowStart + stream.window.size();
    uint64_t lead = bytesPerSecond(stream.stats.kbps ? stream.stats.kbps : m_options.bitrate) * static_cast<uint64_t>(m_options.startLeadMs) / 1000;
    if (end >= stream.fileSize || end >= stream.startOffset + lead)
        stream.ready = true;
    if (stream.pendingSeekMs >= 0 && stream.headDone) {
        int64_t at = stream.pendingSeekMs;
        stream.pendingSeekMs = -1;
        beginSeek(stream, at);
    }
}

bool AudioPlayer::takeHead(Stream& stream, const uint8_t* data, size_t size)
{
    if (size < kSpotifyHeaderBytes + 27 || memcmp(data, "OggS", 4)) {
        log("player: load " + std::to_string(stream.stats.load) + " doesn't start with an Ogg page after decrypting");
        fail(stream, PlayerFailure::Kind::BadStream);
        return false;
    }
    Normalization normalization;
    if (readNormalization(data, size, normalization)) {
        stream.gain = m_options.normalize ? normalizationFactor(normalization) : 1.0f;
        char line[160];
        snprintf(line, sizeof(line), "player: load %d track gain %.2f dB, peak %.3f, playing at %.3f", stream.stats.load,
            static_cast<double>(normalization.trackGainDb), static_cast<double>(normalization.trackPeak), static_cast<double>(stream.gain));
        log(line);
    } else
        log("player: load " + std::to_string(stream.stats.load) + " has no usable gain, playing at 1");
    stream.stats.gain = stream.gain;
    // The Vorbis stream's header pages, up to the first page that ends an audio packet.
    size_t at = kSpotifyHeaderBytes;
    bool first = true;
    while (true) {
        OggPageInfo page;
        OggResult result = readOggPage(data + at, size - at, page);
        if (result != OggResult::Page || at + page.size > kMaxHeaderBytes) {
            log("player: load " + std::to_string(stream.stats.load) + " Vorbis headers don't read, " + std::to_string(at) + " bytes in");
            fail(stream, PlayerFailure::Kind::BadStream);
            return false;
        }
        if (first) {
            const uint8_t* packet = data + at + 27 + data[at + 26];
            size_t packetSize = page.size - 27 - data[at + 26];
            if (!(page.flags & 0x02) || packetSize < 30 || packet[0] != 1 || memcmp(packet + 1, "vorbis", 6)) {
                log("player: load " + std::to_string(stream.stats.load) + " has no Vorbis identification header");
                fail(stream, PlayerFailure::Kind::BadStream);
                return false;
            }
            stream.channels = packet[11];
            stream.rate = readLe32(packet + 12);
            if (stream.channels < 1 || stream.channels > kVorbisMaxChannels || stream.rate < 8000 || stream.rate > 192000) {
                log("player: load " + std::to_string(stream.stats.load) + " has " + std::to_string(stream.channels) + " channels at "
                    + std::to_string(stream.rate) + " Hz, which this doesn't play");
                fail(stream, PlayerFailure::Kind::BadStream);
                return false;
            }
            first = false;
        } else if (page.granule > 0)
            break;
        at += page.size;
    }
    stream.headers.assign(data + kSpotifyHeaderBytes, data + at);
    stream.audioStart = at;
    stream.headDone = true;
    stream.windowStart = 0;
    stream.taken = at;
    stream.scanAt = at;
    stream.contiguousEnd = at;
    stream.startOffset = at;
    stream.startSample = 0;
    ++stream.generation;
    log("player: load " + std::to_string(stream.stats.load) + " Vorbis at " + std::to_string(stream.rate) + " Hz, "
        + std::to_string(stream.channels) + " channels, headers " + std::to_string(stream.headers.size()) + " bytes");
    return true;
}

void AudioPlayer::scanPages(Stream& stream)
{
    if (stream.scanBroken || !stream.headDone)
        return;
    uint64_t end = stream.windowStart + stream.window.size();
    while (stream.scanAt >= stream.windowStart && stream.scanAt < end) {
        const uint8_t* at = stream.window.data() + (stream.scanAt - stream.windowStart);
        OggPageInfo page;
        OggResult result = readOggPage(at, static_cast<size_t>(end - stream.scanAt), page);
        if (result == OggResult::NeedMore)
            return;
        if (result == OggResult::Bad) {
            // The decoder decides about a broken stream; seeks past here go by bisection.
            stream.scanBroken = true;
            log("player: load " + std::to_string(stream.stats.load) + " has a page that doesn't read at byte " + std::to_string(stream.scanAt));
            return;
        }
        if (page.granule > 0) {
            auto& index = stream.index;
            bool spaced = index.empty() || stream.scanAt >= index.back().first + kIndexEvery || stream.scanAt < index.back().first;
            if (spaced && index.size() < kMaxIndex) {
                auto place = std::upper_bound(index.begin(), index.end(), std::make_pair(stream.scanAt, INT64_MAX));
                if (place == index.begin() || std::prev(place)->first + kIndexEvery <= stream.scanAt)
                    index.insert(place, { stream.scanAt, page.granule });
            }
            if (stream.scanAt == stream.contiguousEnd)
                stream.contiguousGranule = page.granule;
        }
        if (stream.scanAt == stream.contiguousEnd)
            stream.contiguousEnd += page.size;
        stream.scanAt += page.size;
    }
}

void AudioPlayer::beginSeek(Stream& stream, int64_t positionMs)
{
    if (!stream.headDone || stream.stage != Stream::Stage::Streaming) {
        stream.pendingSeekMs = positionMs;
        return;
    }
    stream.pendingSeekMs = -1;
    int64_t target = positionMs * stream.rate / 1000;
    if (target <= 0) {
        startAt(stream, stream.audioStart, 0, nullptr, 0);
        return;
    }
    // A page half a second before the target, so the decoder knows where it is by then.
    int64_t aim = target - static_cast<int64_t>(stream.rate / 2);
    uint64_t offset = stream.audioStart;
    int64_t granule = 0;
    for (auto& entry : stream.index) {
        if (entry.second <= aim && entry.first < stream.contiguousEnd) {
            offset = entry.first;
            granule = entry.second;
        }
    }
    if (target <= stream.contiguousGranule) {
        startAt(stream, offset, target, nullptr, 0);
        return;
    }
    for (auto& entry : stream.index) {
        if (entry.second <= aim && entry.first > offset) {
            offset = entry.first;
            granule = entry.second;
        }
    }
    stream.seeking = true;
    stream.ready = false;
    stream.decodedAll = false;
    ++stream.generation;
    stream.seekTarget = target;
    stream.loOffset = offset;
    stream.loGranule = granule;
    stream.hiOffset = stream.fileSize;
    int64_t total = stream.durationMs > 0 ? stream.durationMs * stream.rate / 1000 : 0;
    stream.hiGranule = std::max(total, target + 1);
    stream.probes = 0;
    stream.retryAt = 0;
    log("player: load " + std::to_string(stream.stats.load) + " seeks to " + std::to_string(positionMs) + " ms past what it read, by bisection");
}

void AudioPlayer::startAt(Stream& stream, uint64_t offset, int64_t sample, const uint8_t* bytes, size_t size)
{
    ++stream.generation;
    stream.seeking = false;
    stream.decodedAll = false;
    stream.ready = false;
    stream.startOffset = offset;
    stream.startSample = sample;
    uint64_t end = stream.windowStart + stream.window.size();
    if (bytes) {
        stream.window.assign(bytes, bytes + std::min(size, stream.capacity));
        stream.windowStart = offset;
    } else if (offset < stream.windowStart || offset > end) {
        stream.window.clear();
        stream.windowStart = offset;
    }
    stream.taken = offset;
    if (stream.scanAt < stream.windowStart || stream.scanAt > stream.windowStart + stream.window.size() || offset > stream.scanAt)
        stream.scanAt = offset;
    stream.scanBroken = false;
    scanPages(stream);
    uint64_t lead = bytesPerSecond(stream.stats.kbps ? stream.stats.kbps : m_options.bitrate) * static_cast<uint64_t>(m_options.startLeadMs) / 1000;
    end = stream.windowStart + stream.window.size();
    stream.ready = stream.fileSize && (end >= stream.fileSize || end >= offset + lead);
}

void AudioPlayer::probe(Stream& stream)
{
    int64_t target = stream.seekTarget;
    uint64_t span = stream.hiOffset > stream.loOffset ? stream.hiOffset - stream.loOffset : 0;
    if (span <= kProbeBytes || stream.probes >= kSeekProbes) {
        log("player: load " + std::to_string(stream.stats.load) + " seek lands after " + std::to_string(stream.probes) + " probes");
        std::lock_guard<std::mutex> locker(m_lock);
        startAt(stream, stream.loOffset, target, nullptr, 0);
        return;
    }
    int64_t granules = std::max<int64_t>(stream.hiGranule - stream.loGranule, 1);
    double fraction = static_cast<double>(target - stream.loGranule) / static_cast<double>(granules);
    fraction = std::min(std::max(fraction, 0.0), 1.0);
    uint64_t guess = stream.loOffset + static_cast<uint64_t>(fraction * static_cast<double>(span));
    guess = guess > kProbeBytes / 2 ? guess - kProbeBytes / 2 : 0;
    guess = std::max(guess, stream.loOffset);
    if (guess + kProbeBytes > stream.hiOffset)
        guess = stream.hiOffset > kProbeBytes ? stream.hiOffset - kProbeBytes : 0;
    uint64_t last = std::min(guess + kProbeBytes, stream.fileSize) - 1;
    std::string body;
    uint64_t total = 0;
    int status = 0;
    if (!fetchRange(stream, guess, last, body, total, status)) {
        cdnFailed(stream, status);
        return;
    }
    stream.tries = 0;
    ++stream.probes;
    stream.stats.bytes += body.size();
    stream.decrypt->apply(guess, reinterpret_cast<uint8_t*>(&body[0]), body.size());
    const uint8_t* data = reinterpret_cast<const uint8_t*>(body.data());
    size_t at = 0;
    OggPageInfo page;
    long found = -1;
    while (at < body.size()) {
        long next = findOggPage(data + at, body.size() - at, page);
        if (next < 0)
            break;
        if (page.granule > 0) {
            found = static_cast<long>(at) + next;
            break;
        }
        at += static_cast<size_t>(next) + page.size;
    }
    if (found < 0) {
        // No page ends a packet in here: the target is before it.
        stream.hiOffset = guess;
        return;
    }
    uint64_t pageOffset = guess + static_cast<uint64_t>(found);
    if (page.granule > target) {
        stream.hiOffset = pageOffset;
        stream.hiGranule = page.granule;
        return;
    }
    stream.loOffset = pageOffset;
    stream.loGranule = page.granule;
    if (target - page.granule <= static_cast<int64_t>(stream.rate) * 2) {
        log("player: load " + std::to_string(stream.stats.load) + " seek lands after " + std::to_string(stream.probes) + " probes");
        std::lock_guard<std::mutex> locker(m_lock);
        startAt(stream, pageOffset, target, data + found, body.size() - static_cast<size_t>(found));
    }
}

void AudioPlayer::checkEnd()
{
    if (!m_current || m_ended)
        return;
    if (m_next) {
        for (auto& segment : m_segments) {
            if (segment.stream == m_next->id && segment.generation == m_next->generation && m_played >= segment.startFrame) {
                m_current->stats.framesPlayed = segment.startFrame;
                m_current->stats.outcome = "played";
                log("player: load " + std::to_string(m_current->stats.load) + " ended, load " + std::to_string(m_next->stats.load)
                    + " follows with no gap");
                retire(m_current, "played");
                m_current = std::move(m_next);
                growWindow(*m_current);
                m_ended = true;
                m_promoted = true;
                return;
            }
        }
    }
    Stream& stream = *m_current;
    if (stream.decodedAll && !stream.endReported && m_pcmRead == m_pcmWritten && m_played >= m_pcmWritten) {
        stream.endReported = true;
        stream.stats.framesPlayed = m_pcmWritten;
        stream.stats.outcome = "played";
        log("player: load " + std::to_string(stream.stats.load) + " ended");
        m_ended = true;
    }
}

// The decode side.

bool AudioPlayer::decodeStep()
{
    std::shared_ptr<Stream> stream;
    std::vector<uint8_t> headers;
    bool reset = false;
    bool eof = false;
    int generation = 0;
    int64_t startSample = 0;
    bool fromStart = false;
    float gain = 1;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        auto decodable = [](const std::shared_ptr<Stream>& s) {
            return s && s->stage == Stream::Stage::Streaming && s->headDone && s->decrypt && !s->seeking && !s->decodedAll;
        };
        if (decodable(m_current))
            stream = m_current;
        else if (m_current && m_current->decodedAll && !m_padded && decodable(m_next)
            && (!m_ringRate || (m_next->rate == m_ringRate && m_next->channels == m_ringChannels)))
            stream = m_next;
        if (!stream)
            return false;
        auto& decode = stream->decode;
        generation = stream->generation;
        if (decode.generation != generation) {
            reset = true;
            decode.generation = generation;
            headers = stream->headers;
            startSample = stream->startSample;
            fromStart = stream->startOffset == stream->audioStart;
            gain = stream->gain;
            decode.start = decode.end = 0;
            decode.pendingFrames = decode.pendingAt = 0;
        }
        if (decode.input.empty()) {
            decode.input.resize(kDecodeInputBytes);
            decode.pending.resize(kPendingFrames * kVorbisMaxChannels);
            stream->decodeBytes = kVorbisArenaBytes + decode.input.size() + decode.pending.size() * sizeof(int16_t);
        }
        if (decode.start && (decode.start == decode.end || decode.start > decode.input.size() / 2)) {
            memmove(decode.input.data(), decode.input.data() + decode.start, decode.end - decode.start);
            decode.end -= decode.start;
            decode.start = 0;
        }
        uint64_t end = stream->windowStart + stream->window.size();
        if (stream->taken >= stream->windowStart && stream->taken < end && decode.end < decode.input.size()) {
            size_t count = static_cast<size_t>(std::min<uint64_t>(end - stream->taken, decode.input.size() - decode.end));
            memcpy(decode.input.data() + decode.end, stream->window.data() + (stream->taken - stream->windowStart), count);
            decode.end += count;
            stream->taken += count;
        }
        eof = stream->fileSize && stream->taken >= stream->fileSize;
    }

    auto& decode = stream->decode;
    if (reset) {
        decode.vorbis = std::make_unique<VorbisStream>();
        decode.vorbis->setGain(gain);
        decode.clipsSeen = 0;
        size_t used = 0;
        decode.failed = decode.vorbis->decode(headers.data(), headers.size(), used) != VorbisStream::Status::Took;
        decode.positioned = fromStart;
        decode.next = 0;
        decode.discardUntil = startSample;
        decode.done = false;
        decode.segmentOpen = false;
        if (!fromStart)
            decode.vorbis->flush();
    }
    size_t produced = 0;
    if (decode.pendingAt == decode.pendingFrames)
        decode.pendingFrames = decode.pendingAt = 0;
    while (!decode.failed && !decode.done && decode.pendingFrames + kVorbisMaxFrames <= kPendingFrames && produced < kPendingFrames) {
        size_t used = 0;
        VorbisStream::Status status = decode.vorbis->decode(decode.input.data() + decode.start, decode.end - decode.start, used);
        if (status == VorbisStream::Status::Failed) {
            decode.failed = true;
            break;
        }
        if (status == VorbisStream::Status::NeedMore) {
            if (eof)
                decode.done = true;
            else if (decode.start == 0 && decode.end == decode.input.size())
                decode.failed = true;
            break;
        }
        decode.start += used;
        if (m_options.trace) {
            uint64_t clips = decode.vorbis->clipped();
            m_traceClips += clips - decode.clipsSeen;
            decode.clipsSeen = clips;
        }
        size_t frames = decode.vorbis->frames();
        if (!frames)
            continue;
        int64_t first;
        if (!decode.positioned) {
            int64_t offset = decode.vorbis->sampleOffset();
            if (offset < 0)
                continue;
            first = offset - static_cast<int64_t>(frames);
            decode.positioned = true;
        } else
            first = decode.next;
        decode.next = first + static_cast<int64_t>(frames);
        size_t skip = 0;
        if (decode.discardUntil > first)
            skip = static_cast<size_t>(std::min<int64_t>(decode.discardUntil - first, static_cast<int64_t>(frames)));
        if (skip == frames)
            continue;
        int channels = decode.vorbis->channels();
        if (decode.pendingFrames == decode.pendingAt) {
            decode.pendingFrames = decode.pendingAt = 0;
            decode.pendingSample = first + static_cast<int64_t>(skip);
        }
        memcpy(decode.pending.data() + decode.pendingFrames * static_cast<size_t>(channels),
            decode.vorbis->pcm() + skip * static_cast<size_t>(channels), (frames - skip) * static_cast<size_t>(channels) * sizeof(int16_t));
        decode.pendingFrames += frames - skip;
        produced += frames - skip;
    }

    std::lock_guard<std::mutex> locker(m_lock);
    bool live = (stream == m_current || stream == m_next) && stream->generation == generation;
    if (!live)
        return true;
    if (decode.failed) {
        log("player: load " + std::to_string(stream->stats.load) + " decoder stopped, error " + std::to_string(decode.vorbis ? decode.vorbis->error() : -1));
        fail(*stream, PlayerFailure::Kind::BadStream);
        return true;
    }
    if (decode.vorbis && (decode.vorbis->sampleRate() != stream->rate || decode.vorbis->channels() != stream->channels)) {
        fail(*stream, PlayerFailure::Kind::BadStream);
        return true;
    }
    size_t waiting = decode.pendingFrames - decode.pendingAt;
    size_t committed = 0;
    if (waiting) {
        if (!m_ringRate && m_pcmWritten == 0) {
            m_ringRate = stream->rate;
            m_ringChannels = stream->channels;
        }
        if (m_ringRate == stream->rate && m_ringChannels == stream->channels) {
            if (!decode.segmentOpen) {
                m_segments.push_back({ stream->id, generation, m_pcmWritten, decode.pendingSample });
                if (m_segments.size() > 8)
                    m_segments.erase(m_segments.begin());
                decode.segmentOpen = true;
                if (!stream->stats.firstAudioMs) {
                    stream->stats.firstAudioMs = static_cast<uint32_t>(m_parts.clock.monotonicMs() - stream->loadedAt);
                    log("player: load " + std::to_string(stream->stats.load) + " first audio decoded " + std::to_string(stream->stats.firstAudioMs)
                        + " ms after the load");
                }
            }
            size_t space = kPcmRingFrames - static_cast<size_t>(m_pcmWritten - m_pcmRead);
            size_t count = std::min(waiting, space);
            size_t channels = static_cast<size_t>(m_ringChannels);
            for (size_t i = 0; i < count;) {
                size_t slot = static_cast<size_t>((m_pcmWritten + i) % kPcmRingFrames);
                size_t run = std::min(count - i, kPcmRingFrames - slot);
                memcpy(m_ring.data() + slot * channels, decode.pending.data() + (decode.pendingAt + i) * channels, run * channels * sizeof(int16_t));
                i += run;
            }
            m_pcmWritten += count;
            committed = count;
            decode.pendingAt += count;
            decode.pendingSample += static_cast<int64_t>(count);
        }
    }
    if (decode.done && decode.pendingAt == decode.pendingFrames) {
        stream->decodedAll = true;
        if (decode.vorbis)
            m_clipped += decode.vorbis->clipped();
        // Only one stream decodes at a time, so its decoder goes before the next one's comes.
        decode.vorbis.reset();
        std::vector<uint8_t>().swap(decode.input);
        std::vector<int16_t>().swap(decode.pending);
        decode.pendingFrames = decode.pendingAt = 0;
        stream->decodeBytes = 0;
    }
    account();
    return produced > 0 || reset || committed > 0;
}

// The audio side.

bool AudioPlayer::audioStep()
{
    AudioSink& sink = m_parts.sink;
    uint64_t played = m_sinkOpen ? sink.playedFrames() : 0;
    size_t space = m_sinkOpen ? sink.space() : 0;
    size_t queued = m_sinkOpen ? sink.queued() : 0;
    unsigned sinkUnderruns = m_sinkOpen ? sink.underruns() : 0;
    bool foreground = sink.foreground();
    uint64_t now = m_parts.clock.monotonicMs();
    bool closeNow = false, openNow = false, playNow = false, pauseNow = false;
    size_t count = 0;
    size_t pad = 0;
    uint32_t rate = 0;
    int channels = 0;
    float traceGain = 1;
    size_t traceWaiting = 0;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        traceGain = m_current ? m_current->gain : 1.0f;
        if (!foreground && !m_homeAway) {
            m_homeAway = true;
            if (m_wantPlay)
                m_homeEvent = -1;
        } else if (foreground && m_homeAway) {
            m_homeAway = false;
            m_homeEvent = 1;
        }
        if (m_flushSink) {
            m_flushSink = false;
            closeNow = m_sinkOpen;
            m_sinkPlaying = false;
            m_played = 0;
        } else {
            size_t available = static_cast<size_t>(m_pcmWritten - m_pcmRead);
            if (m_sinkOpen) {
                m_played = played;
                if (sinkUnderruns > m_sinkUnderruns)
                    m_sinkUnderruns = sinkUnderruns;
            }
            if (!m_sinkOpen) {
                if (available && m_ringRate && now >= m_sinkRetryAt) {
                    openNow = true;
                    rate = m_ringRate;
                    channels = m_ringChannels;
                }
            } else {
                size_t frameSize = static_cast<size_t>(m_ringChannels);
                count = std::min(std::min(available, space), kFeedFrames);
                for (size_t i = 0; i < count;) {
                    size_t slot = static_cast<size_t>((m_pcmRead + i) % kPcmRingFrames);
                    size_t run = std::min(count - i, kPcmRingFrames - slot);
                    memcpy(m_feed.data() + i * frameSize, m_ring.data() + slot * frameSize, run * frameSize * sizeof(int16_t));
                    i += run;
                }
                m_pcmRead += count;
                available -= count;
                traceWaiting = available;
                bool want = m_wantPlay && !m_homeAway;
                bool done = m_current && m_current->decodedAll;
                bool ready = m_current && (m_current->ready || done);
                size_t buffered = queued + count + available;
                if (want && !m_sinkPlaying) {
                    if ((ready && buffered >= kStartPcmFrames) || (done && buffered)) {
                        playNow = true;
                        m_sinkPlaying = true;
                        m_buffering = false;
                    }
                } else if (!want && m_sinkPlaying) {
                    pauseNow = true;
                    m_sinkPlaying = false;
                } else if (m_sinkPlaying && !available && !count && queued < kRebufferFrames) {
                    bool continues = m_next && m_next->decode.segmentOpen;
                    if (!done) {
                        pauseNow = true;
                        m_sinkPlaying = false;
                        m_buffering = true;
                        ++m_underruns;
                        log("player: ran dry with " + std::to_string(queued) + " frames queued, waiting for more");
                    } else if (!m_padded && !continues) {
                        m_padded = true;
                        pad = std::min(space, kPadFrames);
                    }
                }
            }
        }
    }
    if (closeNow) {
        sink.pause();
        sink.close();
        m_sinkOpen = false;
        return true;
    }
    if (openNow) {
        m_sinkOpen = sink.open(rate, static_cast<uint32_t>(channels));
        if (m_sinkOpen) {
            m_sinkFailures = 0;
            m_sinkRate = rate;
            m_sinkChannels = channels;
            m_trace.begin(rate, channels);
            if (std::exchange(m_sinkOpenFailed, false))
                log("player: the sink opened after failing");
            return true;
        }
        m_sinkRetryAt = now + kSinkRetryMs;
        ++m_sinkFailures;
        if (!std::exchange(m_sinkOpenFailed, true))
            log("player: the sink didn't open at " + std::to_string(rate) + " Hz, trying again every " + std::to_string(kSinkRetryMs) + " ms");
        return false;
    }
    if (count)
        sink.write(m_feed.data(), count);
    if (m_options.trace && m_sinkOpen)
        traceAudio(count, traceGain, queued, traceWaiting);
    if (pad) {
        memset(m_feed.data(), 0, pad * static_cast<size_t>(m_sinkChannels) * sizeof(int16_t));
        sink.write(m_feed.data(), pad);
    }
    if (playNow)
        sink.play();
    if (pauseNow)
        sink.pause();
    return count || pad || playNow || pauseNow;
}

// CONNECT_AUDIO_TRACE: the frames just fed count toward this second's line, which goes out once a second.
void AudioPlayer::traceAudio(size_t count, float gain, size_t queued, size_t waiting)
{
    if (count)
        m_trace.add(m_feed.data(), count);
    uint64_t now = m_parts.clock.monotonicMs();
    if (!m_trace.due(now))
        return;
    AudioTrace::Context context;
    uint64_t clips = m_traceClips;
    context.clipped = clips - m_traceClipsReported;
    m_traceClipsReported = clips;
    context.gain = gain;
    context.sinkQueued = queued + count;
    context.decodedWaiting = waiting;
    context.lateFrames = m_parts.sink.lateFrames();
    context.underruns = m_underruns + m_sinkUnderruns;
    std::string line = m_trace.take(now, m_sinkPlaying, context);
    if (!line.empty())
        log(line);
}

bool AudioPlayer::idleWantsPlay()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_wantPlay;
}

bool AudioPlayer::start(Executor& executor)
{
    if (m_running.exchange(true))
        return true;
    auto loop = [this](bool decode) {
        ++m_threads;
        while (m_running) {
            bool busy = decode ? decodeStep() : audioStep();
            if (!busy)
                m_parts.clock.sleepMs(idleWantsPlay() ? (decode ? 4 : 5) : kPausedSleepMs);
        }
        --m_threads;
    };
    bool posted = executor.post(Row::Decode, [loop] { loop(true); });
    posted = executor.post(Row::Audio, [loop] { loop(false); }) && posted;
    if (!posted)
        m_running = false;
    return posted;
}

bool AudioPlayer::stopThreads()
{
    if (!m_running.exchange(false))
        return m_threads == 0;
    for (int i = 0; i < 200 && m_threads > 0; ++i)
        m_parts.clock.sleepMs(5);
    return m_threads == 0;
}

bool AudioPlayer::shutdown()
{
    bool stopped = stopThreads();
    if (!stopped) {
        log("player: threads still running after 1 s, the sink closes once they end");
        while (m_threads > 0)
            m_parts.clock.sleepMs(5);
        log("player: threads ended");
    }
    m_parts.sink.close();
    return stopped;
}

} // namespace App
