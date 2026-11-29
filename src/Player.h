// What plays a track for the Connect state. FakePlayer counts the clock and ends tracks at their
// duration; AudioPlayer fetches, decrypts and decodes the real thing. Every call is from the
// network thread.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace App {

class Spclient;

// How long before a track's end the device names the one after it to preload().
constexpr int64_t kPreloadAheadMs = 30000;
// Tracks skipped one after another because they can't play, before the device stops trying.
constexpr int kMaxSkipsInRow = 10;

// What the player gets from the session once it's signed in: spclient for the metadata and the
// storage-resolve call, the access point for the key request, and the country and catalogue the
// access point told it.
struct PlayerLink {
    Spclient* spclient { nullptr };
    std::function<bool(uint8_t cmd, const std::vector<uint8_t>& payload)> send;
    std::function<std::string()> country;
    std::function<std::string()> catalogue;
};

// Why the loaded track can't play. The device skips it.
struct PlayerFailure {
    enum class Kind {
        None,
        // The access point refused the audio key, with code.
        KeyRefused,
        // No answer to the key request after every try.
        KeyTimeout,
        // An answer that was too short or too long.
        KeyBadAnswer,
        // Restricted for the account or the country, or not out yet, and no alternative plays.
        Unavailable,
        // No Ogg Vorbis file.
        NoFile,
        // Metadata, storage-resolve or the CDN failed after every try.
        Network,
        // The file isn't Ogg Vorbis as expected, or the decoder gave up on it.
        BadStream,
        // The decode and audio threads didn't start, so nothing can play.
        PlayerDown,
        // The sink didn't open after a few tries, so nothing is heard. It keeps trying.
        NoAudioOutput,
    };
    Kind kind { Kind::None };
    uint16_t code { 0 };
};
inline const char* playerFailureName(PlayerFailure::Kind kind)
{
    switch (kind) {
    case PlayerFailure::Kind::None: return "none";
    case PlayerFailure::Kind::KeyRefused: return "key refused";
    case PlayerFailure::Kind::KeyTimeout: return "no key answer";
    case PlayerFailure::Kind::KeyBadAnswer: return "bad key answer";
    case PlayerFailure::Kind::Unavailable: return "not available";
    case PlayerFailure::Kind::NoFile: return "no Ogg Vorbis file";
    case PlayerFailure::Kind::Network: return "network";
    case PlayerFailure::Kind::BadStream: return "bad stream";
    case PlayerFailure::Kind::PlayerDown: return "audio player not running";
    case PlayerFailure::Kind::NoAudioOutput: return "audio output didn't open";
    }
    return "?";
}

class Player {
public:
    virtual ~Player() = default;
    // Loads the track, spotify:track:<id>, at the position, playing or paused. What was loaded
    // goes. durationMs is the metadata's, 0 when it isn't known.
    virtual void load(const std::string& uri, int64_t durationMs, int64_t positionMs, bool play) = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void seek(int64_t positionMs) = 0;
    // Nothing loaded after this.
    virtual void stop() = 0;
    // Where the loaded track is, ms.
    virtual int64_t position() = 0;
    // The loaded track played to its end.
    virtual bool ended() = 0;

    // The session's side, once it's signed in.
    virtual void link(const PlayerLink&) { }
    // A packet from the access point the session doesn't handle itself.
    virtual void packet(uint8_t, const std::vector<uint8_t>&) { }
    // The player's network work, on every pass of the network thread.
    virtual void step() { }
    // The track that comes next, so it can start with no gap. A later load of the same uri at 0
    // picks it up.
    virtual void preload(const std::string&, int64_t) { }
    virtual PlayerFailure failure() { return { }; }
    // Playing, but waiting for audio.
    virtual bool buffering() { return false; }
    // The stream quality in kbit/s and the loudness gain for the tracks loaded after this call.
    virtual void setQuality(int) { }
    virtual void setNormalize(bool) { }
    // -1 once the HOME menu took the audio away while it played, 1 once it's back, 0 otherwise.
    virtual int foregroundChange() { return 0; }
};

} // namespace App
