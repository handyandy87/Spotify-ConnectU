// A track's music video: whether the track's metadata names one, and whether anything here can
// play it. The metadata names it in original_video, a list of gids. The track is offered as a video
// only when the playable check turns a gid into a stream the page can load; with no check, which is
// the real app's case until a clear stream is captured, a track with a video stays "marked" and the
// page never shows the pill.
#pragma once

#include "Spclient.h"
#include "TrackFiles.h"

#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <vector>

namespace App {

// A track settles this long before it is asked about, and an error is asked again after
// kVideoRetryMs, kVideoRetries times.
constexpr uint64_t kVideoSettleMs = 1200;
// A track that begins within this long after a page command changed the track counts as the page's own.
constexpr uint64_t kLocalTrackMs = 10000;
constexpr uint64_t kVideoRetryMs = 20000;
constexpr int kVideoRetries = 2;

// A stream the page loads into its video element. The audio stays the player's, so the page plays
// this one muted and keeps it at the track's position.
struct VideoStream {
    std::string url;
    std::string mime;
};

class VideoSource {
public:
    enum class State { None, Marked, Ready, Error };
    struct Result {
        State state { State::Error };
        size_t videos { 0 };
        VideoStream stream;
        bool cached { false };
    };
    // The track's extended metadata answer, as Spclient::extendedMetadata gives it for one uri.
    using Metadata = std::function<SpclientResult(const std::string& uri)>;
    // Turns the first gid of a track's videos into a stream, false when it can't be played here.
    using Playable = std::function<bool(const std::vector<uint8_t>& gid, VideoStream&)>;

    // shape is CONNECT_VIDEO_SHAPE=1: for a track with a video, the structure of its original_video
    // messages and of the answers for the first gid asked as a track and as an episode, logged
    // with no values.
    VideoSource(Metadata, Playable, std::function<void(const std::string&)> log, bool shape = false);

    // Blocks on the network thread for one request when the track isn't cached. Errors aren't
    // cached, so the next ask tries again.
    Result probe(const std::string& trackUri);

    size_t cachedTracks() const { return m_cache.size(); }
    int requests() const { return m_requests; }
    // The asks the shape probe made, two per track that carries a video and isn't cached.
    int shapeRequests() const { return m_shapeRequests; }

private:
    struct Entry {
        std::string uri;
        Result result;
    };
    void log(const std::string&);
    void shapeVideos(const PlayableTrack&);
    void shapeGidAs(const char* kind, const std::vector<uint8_t>& gid);

    Metadata m_metadata;
    Playable m_playable;
    std::function<void(const std::string&)> m_log;
    std::list<Entry> m_cache;
    bool m_shape;
    int m_requests { 0 };
    int m_shapeRequests { 0 };
};

const char* videoStateName(VideoSource::State);

// The videoState event's detail: {trackId, state, fullscreen, auto}, state being none, marked, ready or error.
// fullscreen is whether the video view opens full screen, auto whether it opens by itself, for a
// track that started some way other than a command from the page.
std::string videoStateJSON(const std::string& trackUri, const char* state, bool fullscreen = true, bool autoOpen = false);
// The videoStream event's detail: {trackId, url, mime}.
std::string videoStreamJSON(const std::string& trackUri, const VideoStream&);

} // namespace App
