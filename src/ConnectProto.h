// The connect-state messages, written and read by hand with Protobuf.h: PutStateRequest out, Cluster,
// ClusterUpdate and TransferState in, and the track metadata and collection calls on spclient. Only
// the fields the app uses are here; the readers skip the rest. Field numbers are connect.proto's,
// player.proto's, transfer_state.proto's, metadata.proto's and collection2v2.proto's.
//
// The context JSON a play command and context-resolve carry is read here too, with Json.h.
#pragma once

#include "Json.h"

#include <cstdint>
#include <string>
#include <vector>

namespace App {

// PutStateReason.
enum class PutReason : uint32_t {
    NewDevice = 3,
    PlayerStateChanged = 4,
    VolumeChanged = 5,
    BecameInactive = 7,
};

// ClusterUpdateReason.
enum class ClusterReason : uint32_t {
    Unknown = 0,
    DevicesDisappeared = 1,
    DeviceStateChanged = 2,
    NewDeviceAppeared = 3,
    DeviceVolumeChanged = 4,
    DeviceAliasChanged = 5,
    DeviceNewConnection = 6,
};

// What the phone sees as this device's volume, which never changes: the TV or the GamePad sets the
// level. 65535 is the top of the service's range.
constexpr uint32_t kFixedVolume = 65535;
constexpr uint32_t kVolumeSteps = 64;
// The service's own caps on the tracks around the current one.
constexpr size_t kMaxPrevTracks = 10;
constexpr size_t kMaxNextTracks = 80;
// More than any account shows, so a hostile cluster can't make the list huge.
constexpr size_t kMaxClusterDevices = 64;
// The context's tracks kept around the current one.
constexpr size_t kMaxContextTracks = 500;

struct ContextTrack {
    std::string uri;
    std::string uid;
    // "context" for the context's own, "queue" for one added to the queue.
    std::string provider { "context" };
};

struct PlayOrigin {
    std::string featureIdentifier;
    std::string featureVersion;
    std::string viewUri;
    std::string referrerIdentifier;
    std::string deviceIdentifier;
};

// The Connect state: what this device tells the cluster it is playing.
struct PlayerState {
    bool active { false };
    std::string sessionId;
    std::string playbackId;
    std::string contextUri;
    std::string contextUrl;
    PlayOrigin origin;
    // An empty uri when nothing is loaded.
    ContextTrack track;
    // Where the track is in the context's list.
    uint32_t index { 0 };
    int64_t durationMs { 0 };
    // The position at positionAt, unix ms.
    int64_t positionMs { 0 };
    uint64_t positionAt { 0 };
    // Something is loaded, paused or not.
    bool playing { false };
    bool paused { false };
    bool buffering { false };
    bool shuffle { false };
    bool repeatContext { false };
    bool repeatTrack { false };
    std::vector<ContextTrack> prevTracks;
    // The queue's first, then the context's.
    std::vector<ContextTrack> nextTracks;
    std::string queueRevision;
    // Unix ms this device became active.
    uint64_t startedPlayingAt { 0 };
    // The sleep timer the phones show: none, a unix ms to pause at, or the end of the track.
    enum class Sleep { None, At, EndOfTrack };
    Sleep sleep { Sleep::None };
    uint64_t sleepAt { 0 };
};

struct DeviceDescription {
    std::string name;
    std::string deviceId;
    std::string clientId;
    std::string softwareVersion;
    bool gzipPushes { true };
    // Announces video/episode and video/track next to the audio types. CONNECT_VIDEO_TYPES=1.
    bool videoTypes { false };
};

struct PutStateFields {
    PutReason reason { PutReason::PlayerStateChanged };
    std::string lastCommandDevice;
    uint32_t lastCommandId { 0 };
    uint64_t hasBeenPlayingForMs { 0 };
    uint64_t clientTimestamp { 0 };
};

std::vector<uint8_t> encodePutStateRequest(const DeviceDescription&, const PlayerState&, const PutStateFields&);
std::vector<uint8_t> encodePlayerState(const PlayerState&);

struct ClusterDevice {
    std::string id;
    // device_info's own id when the same entry carries one that isn't the map key.
    std::string alias;
    // device_info's deduplication_id, which another device's cluster can carry for this one
    // under a key of its own.
    std::string dedupId;
    std::string name;
    // device_info's model with its brand in front, and the first device_aliases display name,
    // for a device that comes without a name.
    std::string model;
    std::string aliasName;
    // Which device_info field numbers below 32 came, for the log.
    uint32_t infoFields { 0 };
    uint32_t type { 0 };
    // Whether device_info carried a name and a type at all.
    bool hasName { false };
    bool hasType { false };
    // 0 to 65535, or -1 when the device didn't say or says disable_volume.
    int32_t volume { -1 };
};

struct Cluster {
    std::string activeDeviceId;
    uint64_t changedAt { 0 };
    // The active device's player state's timestamp.
    uint64_t playerTimestamp { 0 };
    // What the active device's player state says it plays.
    std::string playerTrackUri;
    bool playerPlaying { false };
    bool playerPaused { false };
    std::vector<ClusterDevice> devices;
    std::vector<uint8_t> transferData;
};

struct ClusterUpdate {
    bool hasCluster { false };
    Cluster cluster;
    ClusterReason reason { ClusterReason::Unknown };
};

bool parseCluster(const uint8_t* data, size_t size, Cluster&);
bool parseClusterUpdate(const uint8_t* data, size_t size, ClusterUpdate&);

struct TransferState {
    bool shuffle { false };
    bool repeatContext { false };
    bool repeatTrack { false };
    // Unix ms the position held at.
    int64_t timestamp { 0 };
    int64_t positionMs { 0 };
    bool paused { false };
    ContextTrack current;
    PlayOrigin origin;
    std::string contextUri;
    std::string contextUrl;
    std::string currentUid;
    std::vector<ContextTrack> contextTracks;
    // Pages of the context the transfer named but didn't fill.
    std::vector<std::string> pageUrls;
    std::string nextPageUrl;
    std::vector<ContextTrack> queue;
};

bool parseTransferState(const uint8_t* data, size_t size, TransferState&);

// The tracks of a context as JSON, from a play command or context-resolve.
struct ContextPages {
    std::string uri;
    std::string url;
    std::vector<ContextTrack> tracks;
    std::vector<std::string> pageUrls;
    std::string nextPageUrl;
};

// Reads uri, url and pages[].tracks[] up to kMaxContextTracks; a page with no tracks but a
// page_url goes in pageUrls. False when it isn't an object.
bool readContextJson(const JsonValue&, ContextPages&);
// A ProvidedTrack or ContextTrack as JSON: uri, uid, provider.
bool readTrackJson(const JsonValue&, ContextTrack&);

// The fields the page shows. An episode's show goes in artists too, so a list row reads the same.
struct TrackInfo {
    std::string uri;
    std::string name;
    std::string artists;
    std::string album;
    std::string artistUri;
    std::string albumUri;
    std::string artUrl;
    // The smallest cover, for list rows. Empty when there is none.
    std::string thumbUrl;
    int64_t durationMs { 0 };
    bool episode { false };
    std::string show;
    // The show notes, cut at kMaxShowNotes on a character.
    std::string description;
};

// TRACK_V4 and EPISODE_V4, the kinds extended-metadata gives a Track and an Episode for.
constexpr uint32_t kExtensionTrackV4 = 10;
constexpr uint32_t kExtensionEpisodeV4Kind = 12;
constexpr size_t kMaxMetadataBatch = 50;
constexpr size_t kMaxShowNotes = 4096;

std::vector<uint8_t> encodeExtendedMetadataRequest(const std::vector<std::string>& uris);
// Every TRACK_V4 entry with status 200 that parses as a Track, and every EPISODE_V4 one that parses
// as an Episode. The request asks for EPISODE_V4 for an episode uri and TRACK_V4 for the rest.
bool parseExtendedMetadataResponse(const uint8_t* data, size_t size, std::vector<TrackInfo>&);
bool parseTrack(const uint8_t* data, size_t size, TrackInfo&);
bool parseEpisode(const uint8_t* data, size_t size, TrackInfo&);
// A track or an episode: what the player plays and the queue takes.
bool isPlayableUri(const std::string&);

// The account's resume points for episodes, from the resumption service: ListCurrentStates in,
// CreateResumePointRevision out (resumption.proto in go-librespot).
std::vector<uint8_t> encodeListCurrentStates(const std::string& userName, int32_t pageSize, const std::string& pageToken);
struct ResumePointEntry {
    std::string uri;
    // -1 when the latest revision isn't a position: started, finished and the like.
    int64_t positionMs { -1 };
    bool finished { false };
};
// Up to maxEntries entries; nextPageToken empty at the end.
bool parseListCurrentStates(const uint8_t* data, size_t size, std::vector<ResumePointEntry>&, std::string& nextPageToken, size_t maxEntries);
std::vector<uint8_t> encodeCreateResumePoint(const std::string& userName, const std::string& uri, int64_t positionMs, uint64_t unixMs);

// Liked songs are the "collection" set.
inline constexpr const char* kLikedSongsSet = "collection";
std::vector<uint8_t> encodeCollectionWrite(const std::string& userName, const std::string& set, const std::string& uri, bool remove,
    int64_t addedAtSeconds);
std::vector<uint8_t> encodeCollectionContains(const std::string& userName, const std::string& set, const std::vector<std::string>& uris);
bool parseCollectionContains(const uint8_t* data, size_t size, std::vector<bool>& found);

// spotify:track:<22 base62 characters> for a 16-byte gid, empty when it isn't 16 bytes.
std::string trackUriFromGid(const uint8_t* gid, size_t size);
// The same for any kind: "album", "artist", "show", "episode".
std::string uriFromGid(const char* kind, const uint8_t* gid, size_t size);
// Whether the text is spotify:<kind>:<22 base62 characters>.
bool isSpotifyUri(const std::string&, const char* kind);
std::string hexString(const uint8_t* data, size_t size);

} // namespace App
