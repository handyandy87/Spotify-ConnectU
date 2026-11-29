// What the player needs from a track's metadata: its gid, its audio files and their formats, the
// rules that keep it from playing in a country or on an account, and the alternatives the service
// names for it. The same TRACK_V4 answer from extended-metadata the page's metadata comes from. The
// field numbers, the file order and the restriction rules follow librespot's metadata.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace App {

// AudioFile.Format numbers the service sends.
enum : uint32_t {
    kFormatOggVorbis96 = 0,
    kFormatOggVorbis160 = 1,
    kFormatOggVorbis320 = 2,
};

struct AudioFileRef {
    uint8_t id[20] { };
    uint32_t format { 0 };
};

struct TrackRestriction {
    std::vector<std::string> catalogues;
    // Runs of two-letter codes with nothing between them.
    std::string countriesAllowed;
    std::string countriesForbidden;
    bool hasAllowed { false };
    bool hasForbidden { false };
};

struct PlayableTrack {
    std::vector<uint8_t> gid;
    int64_t durationMs { 0 };
    std::vector<AudioFileRef> files;
    std::vector<TrackRestriction> restrictions;
    // Unix seconds, 0 when the track has none.
    int64_t earliestLive { 0 };
    std::vector<int64_t> availableFrom;
    std::vector<PlayableTrack> alternatives;
    // The gids of the track's music videos (original_video), 16 bytes each. Empty for a track with
    // none, and always for an episode.
    std::vector<std::vector<uint8_t>> videos;
    // Each original_video message as it came, whole, for the structure probe. Only the first
    // kMaxVideos are kept, and one with a gid of another size is kept here though not in videos.
    std::vector<std::vector<uint8_t>> videoMessages;
};

// Caps on what a Track message can make us hold.
constexpr size_t kMaxAudioFiles = 32;
constexpr size_t kMaxRestrictions = 32;
constexpr size_t kMaxAlternatives = 8;
constexpr size_t kMaxVideos = 8;

// The 16-byte gid of spotify:track: or spotify:episode:<22 base62 characters>. False for anything
// else.
bool gidFromUri(const std::string& uri, uint8_t gid[16]);

// One Track message. Alternatives are read one level deep.
bool parsePlayableTrack(const uint8_t* data, size_t size, PlayableTrack&);
// The TRACK_V4 entry for uri in an extended-metadata answer, with status 200, or the EPISODE_V4 one
// for an episode, whose files and restrictions read the same way.
bool findPlayableTrack(const uint8_t* data, size_t size, const std::string& uri, PlayableTrack&);

// Ogg formats in the order to try for a bitrate: 96 gives 96, 160, 320; 160 gives 160, 96, 320;
// 320 gives 320, 160, 96. MP3 and the rest are never picked, since the only decoder is Vorbis.
std::vector<uint32_t> oggOrder(int bitrate);
// The first file in that order, null when the track has no Ogg Vorbis file.
const AudioFileRef* pickFile(const PlayableTrack&, int bitrate);
int formatKbps(uint32_t format);

enum class Availability {
    Playable,
    NoDuration,
    Embargo,
    NotWhitelisted,
    Blacklisted,
    NoOggFile,
};
const char* availabilityName(Availability);

// Whether the account can play the track itself: the length, the embargo and availability dates,
// then the first restriction for the account's catalogue. catalogue is "premium" when the session
// didn't say. The dates are only checked against a clock past kTrustedClockFloor, and the country
// lists only once the country is known: a rule that can't be checked doesn't stop the track. why,
// when given, gets the fields that decided and the rules that were left out, with no account data.
Availability availability(const PlayableTrack&, const std::string& country, const std::string& catalogue, int64_t nowSeconds,
    int bitrate, std::string* why = nullptr);
// The track if it plays, or the first alternative that does, in out. When none does, the track's
// own reason.
Availability choosePlayable(const PlayableTrack&, const std::string& country, const std::string& catalogue, int64_t nowSeconds,
    int bitrate, PlayableTrack& out, bool& alternative, std::string* why = nullptr);
// A Unix time as yyyy-mm-dd, for the log.
std::string dateText(int64_t seconds);

} // namespace App
