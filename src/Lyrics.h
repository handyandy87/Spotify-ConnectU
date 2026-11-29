// Lyrics for the playing track, from spclient's color-lyrics answer with the session's own token:
// the lines, their start times when the service has them, and who supplied the text. The colors in
// the answer are left out.
//
// The request is GET /color-lyrics/v2/track/<base62 id>?format=json&vocalRemoval=false&market=from_token
// with Accept JSON and App-Platform WebPlayer, the way the web player and the open lyrics clients
// ask. The service answers a request it won't take with a 400 and no body. A 400 tries the image
// form, /color-lyrics/v2/track/<id>/image/<cover url, escaped> with the same query, the one the
// web player itself sends, and whichever form last got an answer is tried first after that.
//
// A 403, a 404, an empty answer, an answer with no lines and an instrumental's all count as "none",
// which the page shows quietly. A 400 on every form counts as "refused": the request is wrong, so
// asking again won't help. Anything else that isn't an answer counts as an error. The last
// kLyricsCacheTracks answers stay in memory, kLyricsCacheBytes at most, with "none" among them so a
// track isn't asked for twice. Nothing goes to storage. Each fetch logs its outcome, form, status,
// line count, sync and ms, never the track or the text.
#pragma once

#include "Clock.h"
#include "Spclient.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <vector>

namespace App {

// What one answer may be and hold. A line longer than kLyricsMaxLineBytes is cut at a character.
constexpr size_t kLyricsMaxBody = 256 * 1024;
constexpr size_t kLyricsMaxLines = 1000;
constexpr size_t kLyricsMaxLineBytes = 400;
constexpr size_t kLyricsMaxProviderBytes = 64;
constexpr int64_t kLyricsMaxTimeMs = 24 * 60 * 60 * 1000;
// The memory cache: 4 tracks and 96 KiB of text at most, out of the app's heap.
constexpr size_t kLyricsCacheTracks = 4;
constexpr size_t kLyricsCacheBytes = 96 * 1024;
// How long a track has to stay the playing one before its lyrics are asked for, so skipping
// through a queue doesn't ask for each track.
constexpr uint64_t kLyricsSettleMs = 1200;
// After an error the same track is asked again kLyricsRetries times, kLyricsRetryMs apart.
constexpr int kLyricsRetries = 2;
constexpr uint64_t kLyricsRetryMs = 20000;
inline constexpr const char* kLyricsQuery = "?format=json&vocalRemoval=false&market=from_token";
inline constexpr const char* kLyricsPlatform = "WebPlayer";

enum class LyricsSync { None, Unsynced, Line };

struct LyricsLine {
    int64_t startMs { 0 };
    std::string words;
};

struct Lyrics {
    LyricsSync sync { LyricsSync::None };
    std::vector<LyricsLine> lines;
    // The supplier's name as the service gives it for showing, empty when it gives none.
    std::string provider;
    std::string language;
    bool rtl { false };

    size_t bytes() const;
};

// False when the text isn't a lyrics answer. An answer whose lines have no words in them comes back
// true with sync None.
bool parseLyrics(const std::string& json, Lyrics&);
// "line", "unsynced" or "none".
const char* lyricsSyncName(LyricsSync);
// The 22 character id of spotify:track:<id>, empty for anything else.
std::string lyricsTrackId(const std::string& uri);
// The request path for a base62 id. With a cover url from i.scdn.co it's the image form, with the
// url percent-escaped, otherwise the plain one.
std::string lyricsPath(const std::string& id, const std::string& coverUrl = { });

// The lyrics event's detail: {trackId, sync, synced, provider, language, rtl, lines: [{t, text}]}.
std::string lyricsEventJSON(const std::string& trackUri, const Lyrics&);
// The lyricsState event's detail: {trackId, state}, state being loading, ready, none, refused,
// error (asked again soon) or failed (the retries ran out).
std::string lyricsStateJSON(const std::string& trackUri, const char* state);

class LyricsSource {
public:
    enum class Outcome { Found, None, Refused, Error };
    struct Result {
        Outcome outcome { Outcome::Error };
        Lyrics lyrics;
        // 0 when no answer came, or for a cached one.
        int status { 0 };
        bool cached { false };
    };

    LyricsSource(Spclient&, Clock&, std::function<void(const std::string&)> log);

    // Blocks on the network thread for one request when the track isn't cached, two when the
    // first form gets a 400. coverUrl is the track's cover, for the image form.
    Result fetch(const std::string& trackUri, const std::string& coverUrl = { });

    size_t cachedTracks() const { return m_cache.size(); }
    size_t cachedBytes() const;
    int requests() const { return m_requests; }

private:
    struct Entry {
        std::string uri;
        Result result;
    };
    void remember(const std::string& uri, const Result&);
    void log(const std::string&);

    Spclient& m_spclient;
    Clock& m_clock;
    std::function<void(const std::string&)> m_log;
    std::list<Entry> m_cache;
    int m_requests { 0 };
    // The form tried first: false is the plain one, true the image one.
    bool m_imageFirst { false };
};

const char* lyricsOutcomeName(LyricsSource::Outcome);

} // namespace App
