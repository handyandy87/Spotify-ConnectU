// The real Player: a track's metadata and file, the audio key, storage-resolve, the CDN fetch in
// ranges, AES-128-CTR, Ogg Vorbis, and 16-bit PCM to the sink. Audio is held in memory and never
// written to storage.
//
// Three threads share it, each with its own side, and one lock between them:
//   step()        the network thread: the metadata, the key, storage-resolve and one CDN range at a
//                 time into a window of decrypted bytes ahead of the decoder, at most
//                 bufferSeconds of the file's nominal bitrate plus one chunk
//   decodeStep()  the decode thread: Vorbis from that window into a ring of PCM, kPcmRingFrames long
//   audioStep()   the audio thread: the ring into the sink, which it opens at the stream's own rate
//                 so the console's voices resample it, and the position from the frames it played
// The Mac tests call each step themselves; on the console start() runs the decode and audio sides
// on their rows.
//
// The next track: preload() fetches its key and its first bytes, up to kNextHeadSeconds, and once
// the track before has decoded to its end the decoder goes straight on into it, so it follows with
// no gap. A seek inside what's been fetched starts at the page the index says; past it, the
// position is found by bisection over the file with small range requests.
#pragma once

#include "AudioKey.h"
#include "AudioSink.h"
#include "AudioTrace.h"
#include "Clock.h"
#include "Executor.h"
#include "HttpClient.h"
#include "Player.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace App {

constexpr size_t kChunkBytes = 128 * 1024;
constexpr size_t kProbeBytes = 16 * 1024;
// The decoder's input: one page at the longest Ogg allows, and some.
constexpr size_t kDecodeInputBytes = 80 * 1024;
constexpr size_t kPcmRingFrames = 65536;
// Played before the sink starts, and what it waits for again after running dry.
constexpr size_t kStartPcmFrames = 11025;
// The sink with less than this queued and nothing in the ring has run dry.
constexpr size_t kRebufferFrames = 2048;
constexpr int kNextHeadSeconds = 10;
constexpr int kChunkTries = 3;
constexpr uint32_t kChunkBackoffMs = 500;
// How long a load waits for the login's country code before it checks the track without one.
constexpr uint32_t kCountryWaitMs = 5000;
constexpr uint32_t kCdnTimeoutMs = 10000;
constexpr size_t kMaxCdnUrls = 8;
constexpr size_t kMaxUrlBytes = 4096;
constexpr uint64_t kMaxFileBytes = 512ull * 1024 * 1024;
constexpr int kStorageResolves = 2;
constexpr int kSeekProbes = 10;
constexpr size_t kMaxIndex = 4096;
// An index entry every this many bytes.
constexpr uint64_t kIndexEvery = 32 * 1024;

struct AudioPlayerOptions {
    int bitrate { 160 };
    int bufferSeconds { 30 };
    // Compressed audio ahead of the decoder, at the file's nominal bitrate, before playing starts.
    int startLeadMs { 1000 };
    bool normalize { true };
    // CONNECT_AUDIO_TRACE: a line a second with the level of what goes to the sink.
    bool trace { false };
};

// What happened to one load, for the log and the console probe.
struct TrackStats {
    int load { 0 };
    std::string outcome;
    PlayerFailure failure;
    int keyAttempts { 0 };
    uint16_t keyCode { 0 };
    bool alternative { false };
    int kbps { 0 };
    uint32_t metadataMs { 0 };
    uint32_t keyMs { 0 };
    uint32_t storageMs { 0 };
    uint32_t firstChunkMs { 0 };
    uint32_t firstAudioMs { 0 };
    uint64_t bytes { 0 };
    uint32_t fetchMs { 0 };
    int chunks { 0 };
    int retries { 0 };
    int seeks { 0 };
    float gain { 1 };
    uint64_t framesPlayed { 0 };
};

class AudioPlayer : public Player {
public:
    struct Parts {
        HttpClient& cdn;
        Clock& clock;
        AudioSink& sink;
    };

    AudioPlayer(Parts, AudioPlayerOptions, std::function<void(const std::string&)> log);
    ~AudioPlayer() override;

    // Player, on the network thread.
    void load(const std::string& uri, int64_t durationMs, int64_t positionMs, bool play) override;
    void play() override;
    void pause() override;
    void seek(int64_t positionMs) override;
    void stop() override;
    int64_t position() override;
    bool ended() override;
    void link(const PlayerLink&) override;
    void packet(uint8_t cmd, const std::vector<uint8_t>& payload) override;
    void step() override;
    void preload(const std::string& uri, int64_t durationMs) override;
    void setQuality(int kbps) override { m_options.bitrate = kbps; }
    void setNormalize(bool on) override { m_options.normalize = on; }
    PlayerFailure failure() override;
    bool buffering() override;
    int foregroundChange() override;

    // The decode and audio threads' work. Each says whether it did anything.
    bool decodeStep();
    bool audioStep();
    // Runs those two on the Decode and Audio rows until stopThreads(), which waits up to a second
    // for them to end and says whether they did. The console only.
    bool start(Executor&);
    // After a failed start(): failure() says PlayerDown for every track.
    void markDown() { m_down = true; }
    bool stopThreads();
    // stopThreads(), then the sink's close once both threads are out, however long that takes,
    // since the audio thread feeds the sink. Whether they ended within the second.
    bool shutdown();

    // Bytes the player holds now and at most since it was made, and what the options allow.
    size_t memoryInUse();
    size_t memoryPeak();
    static size_t memoryBudget(int bitrate, int bufferSeconds);

    // Loads that finished, failed or were replaced, the newest last, and the one playing.
    std::vector<TrackStats> history();
    TrackStats current();
    unsigned underruns();
    uint64_t clipped();

private:
    std::atomic<bool> m_down { false };
    struct Stream;
    struct Segment {
        int stream { 0 };
        int generation { 0 };
        uint64_t startFrame { 0 };
        int64_t startSample { 0 };
    };

    std::shared_ptr<Stream> makeStream(const std::string& uri, int64_t durationMs, bool head);
    void retire(std::shared_ptr<Stream>&, const char* outcome);
    void flushRing();
    void growWindow(Stream&);
    // The network side for one stream; http is set once it made a request.
    void advance(Stream&, bool& http);
    bool waitForCountry(Stream&, uint64_t now);
    bool resolveTrack(Stream&);
    bool resolveStorage(Stream&);
    void fetchChunk(Stream&);
    void probe(Stream&);
    bool takeHead(Stream&, const uint8_t* data, size_t size);
    void scanPages(Stream&);
    void beginSeek(Stream&, int64_t positionMs);
    void startAt(Stream&, uint64_t offset, int64_t sample, const uint8_t* bytes, size_t size);
    void fail(Stream&, PlayerFailure::Kind, uint16_t code = 0);
    void cdnFailed(Stream&, int status);
    bool fetchRange(Stream&, uint64_t first, uint64_t last, std::string& body, uint64_t& total, int& status);
    void checkEnd();
    void account();
    void log(const std::string&);

    Parts m_parts;
    AudioPlayerOptions m_options;
    std::function<void(const std::string&)> m_log;
    PlayerLink m_link;
    AudioKeyClient m_keys;

    std::mutex m_lock;
    std::shared_ptr<Stream> m_current;
    std::shared_ptr<Stream> m_next;
    int m_nextId { 1 };
    int m_loads { 0 };
    bool m_wantPlay { false };
    bool m_ended { false };
    // The next stream took over at its first frame, and a load of it at 0 keeps it playing.
    bool m_promoted { false };

    // The PCM ring. Frame numbers count from the last flush, the same as the sink's after it
    // opens again.
    std::vector<int16_t> m_ring;
    uint64_t m_pcmWritten { 0 };
    uint64_t m_pcmRead { 0 };
    uint32_t m_ringRate { 0 };
    int m_ringChannels { 0 };
    std::vector<Segment> m_segments;
    bool m_padded { false };

    // The audio side's view, kept here for the others.
    bool m_flushSink { false };
    uint64_t m_played { 0 };
    bool m_sinkPlaying { false };
    bool m_buffering { false };
    unsigned m_underruns { 0 };
    unsigned m_sinkUnderruns { 0 };
    bool m_homeAway { false };
    int m_homeEvent { 0 };

    size_t m_memoryPeak { 0 };
    std::vector<TrackStats> m_history;
    uint64_t m_clipped { 0 };

    // The audio thread's own.
    bool m_sinkOpen { false };
    // A sink that didn't open is tried again from here, and its failure logged once.
    uint64_t m_sinkRetryAt { 0 };
    bool m_sinkOpenFailed { false };
    // Failed opens since the last one that worked or the last load, read by failure().
    std::atomic<int> m_sinkFailures { 0 };
    uint32_t m_sinkRate { 0 };
    int m_sinkChannels { 0 };
    std::vector<int16_t> m_feed;
    AudioTrace m_trace;
    void traceAudio(size_t count, float gain, size_t queued, size_t waiting);
    // Clips counted as frames are decoded, and the part of them a trace line has reported.
    std::atomic<uint64_t> m_traceClips { 0 };
    uint64_t m_traceClipsReported { 0 };

    bool idleWantsPlay();
    std::atomic<bool> m_running { false };
    std::atomic<int> m_threads { 0 };
};

} // namespace App
