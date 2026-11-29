// The Connect device on top of a signed-in access point session: a login5 token from the welcome's
// credential, the dealer, the device on the account's list, and the phone's commands applied to one
// PlayerState that a Player plays. Everything runs on the network thread, in step().
//
// The order after start(): a token, then the dealer, then on its connection id a PUT with
// NEW_DEVICE that puts "Nintendo Wii U" on the list. A phone that picks it sends transfer, which
// makes this the active device; play, pause, seek and the rest follow as dealer requests. Each one
// is applied, answered with a reply, and the state goes back in a PUT with the command's ids, which
// is the acknowledgment the phone waits for.
//
// Echoes: every PUT comes back as a cluster update naming this device active, and the phone's own
// state arrives the same way before a transfer. Neither is a command. A cluster update only changes
// this device's state when it names another device active with a player timestamp newer than when
// this one became active, which means another device took over. A request with the same sender and
// message id as one already handled is answered and not applied again.
//
// PUTs: at most one every kPutMinIntervalMs, the newest state when a burst comes; a 429 waits for
// Retry-After. A volume message is logged and dropped: the device says disable_volume and never
// reports a new volume.
#pragma once

#include "ConnectProto.h"
#include "Dealer.h"
#include "Login5.h"
#include "Player.h"
#include "Shape.h"
#include "Spclient.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace App {

constexpr uint32_t kPutMinIntervalMs = 200;
constexpr uint32_t kDefaultRetryAfterMs = 10000;
// A new token is fetched this long before the old one ends.
constexpr uint64_t kTokenRefreshAheadMs = 5 * 60 * 1000;
constexpr uint32_t kFirstTokenBackoffMs = 2000;
constexpr uint32_t kMaxTokenBackoffMs = 60000;
// Ids the other devices' names and types are kept for.
constexpr size_t kMaxKnownDevices = 64;
// The longest id and name the cache text keeps.
constexpr size_t kMaxKnownIdBytes = 256;
constexpr size_t kMaxKnownNameBytes = 256;
// The cache's key for a deduplication id, so it can't meet a device id.
inline constexpr const char* kDedupKeyPrefix = "dedup:";
// Where the app keeps the cache text: lines of id=type,name after the account line.
inline constexpr const char* kKnownDevicesFile = "devices.txt";
// Tracks around the current one the page gets with their metadata.
constexpr size_t kWindowBefore = 1;
constexpr size_t kWindowAfter = 40;
constexpr size_t kMaxTrackInfos = 300;
// Commands remembered for the replay check.
constexpr size_t kRecentCommands = 16;
// Previous within this much of the start goes to the track before; past it, back to the start.
constexpr int64_t kRestartThresholdMs = 3000;
// How long a command the page sent through connect-state has to come back over the dealer before
// it is applied here directly.
constexpr uint64_t kOwnCommandRelayMs = 3000;
// How long a page command applied here waits for its relay, which is then dropped once.
constexpr uint64_t kOwnCommandLateMs = 15000;
// Page commands applied here whose relays are remembered at once.
constexpr size_t kOwnCommandsLate = 8;
// How long a transfer to this device that connect-state took (200) or called already delivered
// (410) has to arrive over the dealer before the page is told it failed.
constexpr uint64_t kTransferArriveMs = 5000;
// Uris the snapshot's liked list carries at most.
constexpr size_t kMaxLikedUris = 500;
// The account's episode resume points read at most, in pages of this many.
constexpr size_t kMaxResumePoints = 300;
constexpr int32_t kResumePageSize = 100;
// Resume points are read again after this long.
constexpr uint64_t kResumeRefreshMs = 10 * 60 * 1000;
// An episode's position is written back when it pauses or ends, and at most this often while it plays.
constexpr uint64_t kResumeWriteEveryMs = 60 * 1000;

class ConnectDevice {
public:
    enum class Status {
        Idle,
        // Getting a token.
        SigningIn,
        // Waiting for the dealer and the NEW_DEVICE PUT.
        Connecting,
        // On the device list.
        Ready,
        // login5 refused the credential.
        Refused,
    };

    struct Parts {
        HttpClient& http;
        TlsConnector& tls;
        Clock& clock;
        Random& random;
        Player& player;
    };

    struct Options {
        std::string deviceName;
        std::string deviceId;
        std::string clientId;
        std::string softwareVersion;
        bool gzipPushes { true };
        bool updateContext { true };
        // CONNECT_VIDEO_SHAPE=1: logs the key names of the string maps on the tracks it receives.
        bool videoShape { false };
        // CONNECT_VIDEO_TYPES=1: announces video types too, and logs the shape of the first state after a transfer.
        bool videoTypes { false };
    };

    struct Callbacks {
        // Something the page shows changed.
        std::function<void()> changed;
        // login5 refused the credential.
        std::function<void()> refused;
        // The phone's "log out" for this device came over the dealer.
        std::function<void()> loggedOut;
        // A command the page sent through connect-state came to nothing after its call returned.
        // reason is not-playable, offline or unknown.
        std::function<void(const char* reason)> ownCommandFailed;
        // A transfer to this device that connect-state took never arrived over the dealer.
        std::function<void(const char* reason)> transferFailed;
        std::function<void(const std::string&)> log;
    };

    ConnectDevice(Parts, Options, Callbacks);
    ~ConnectDevice();

    // Signs in with the welcome's credential, which is copied, and goes on to the dealer.
    void start(const std::string& userName, const std::vector<uint8_t>& credential);
    // Says goodbye when active and drops everything but the device list's last answer.
    void stop();
    // Drops the other devices' names and types, for a sign-out.
    void forgetDevices();
    // The names and types kept, as the text of kKnownDevicesFile, and back. The text is read only
    // for the account it was written for, before start; a line that doesn't parse is skipped.
    std::string knownDevicesText() const;
    void loadKnownDevices(const std::string& userName, const std::string& text);
    // True once after a name or type in the cache changed, so the text is worth writing again.
    bool takeKnownDevicesChanged();
    void step(uint32_t waitMs);

    // The page's commands. False when there is nothing to apply them to.
    bool play();
    bool pause();
    bool next();
    bool previous();
    bool seek(int64_t positionMs);
    // Goes up on every accepted seek and every playback load, so the page can tell a jump from the
    // position running on.
    uint64_t positionSerial() const { return m_positionSerial; }
    bool setShuffle(bool);
    // "off", "context" or "track".
    bool setRepeat(const std::string&);
    // A track, album, artist or show: tracks and albums go in the "collection" set, artists in
    // "artist" and shows in "show".
    bool like(const std::string& uri, bool on);
    // Play from the page: a play command to this device through connect-state, the way a phone's
    // comes, with the context and the track to start at (empty for the top). When connect-state
    // refuses it or it doesn't come back over the dealer in kOwnCommandRelayMs, it's applied here.
    bool playFromPage(const std::string& contextUri, const std::string& trackUri);
    // The same with add_to_queue. False while this device isn't the active one.
    bool queueFromPage(const std::string& trackUri);
    // The queue from the page, each sent as set_queue (or skip_next for playQueued) the same way, so
    // the phones see the change. A uid names an entry of the state's next tracks. False while this
    // device isn't the active one or the uid isn't there.
    bool removeFromQueue(const std::string& uid);
    // Moves an entry up (negative) or down among the entries of its own kind: the queue's or the
    // context's.
    bool moveInQueue(const std::string& uid, int places);
    // Takes out every queued entry and leaves the context's.
    bool clearQueue();
    // A track or episode first in the queue.
    bool playNextFromPage(const std::string& uri);
    // Plays the entry now. Queued entries before it go, as a phone does it.
    bool playQueued(const std::string& uid);
    // Asks connect-state to move playback to another device on the account, or with an empty id
    // to this one from the active device. Moving here is taken on a 200 or a 410 (the transfer is
    // already on its way over the dealer) and fails through transferFailed if it doesn't arrive.
    bool transferTo(const std::string& deviceId);
    // Minutes from now, -1 for the end of the playing track, 0 to turn it off. Sent as
    // set_sleep_timer the same way, so phones show it.
    bool setSleepTimer(int minutes);
    // The sleep timer as the page shows it: 0 off, -1 end of track, else unix ms it pauses at.
    int64_t sleepAt() const;
    int sleepMinutes() const { return m_sleepMinutes; }
    // What the active device plays, when it isn't this one.
    const std::string& remoteTrackUri() const { return m_remoteTrackUri; }
    bool remotePaused() const { return m_remotePaused; }
    // Every uri liked through like() or found liked in the window, up to kMaxLikedUris.
    std::vector<std::string> likedUris() const;

    Status status() const { return m_status; }
    const PlayerState& state() const { return m_state; }
    // The player's position now.
    int64_t position();
    // The other devices on the account, this one left out.
    std::vector<ClusterDevice> devices() const;
    const std::string& activeDeviceId() const { return m_activeDeviceId; }
    // The tracks the page lists: up to kWindowBefore before the current one, it, and up to
    // kWindowAfter after, the queue's first.
    std::vector<ContextTrack> window() const;
    // Null when the metadata hasn't come.
    const TrackInfo* trackInfo(const std::string& uri) const;
    bool liked(const std::string& uri) const;
    const std::string& userName() const { return m_tokens.userName(); }
    // What the player gets for its metadata and storage-resolve calls.
    Spclient& spclient() { return m_spclient; }
    // Shown while a track that can't play is skipped, empty otherwise.
    const std::string& notice() const { return m_notice; }
    int skipsInRow() const { return m_skipsInRow; }

    // For the tests and the probe.
    int puts() const { return m_puts; }
    int putsWith(PutReason reason) const;
    int commandsApplied() const { return m_commandsApplied; }
    const Dealer& dealer() const { return m_dealer; }
    const TokenProvider& tokens() const { return m_tokens; }

private:
    struct KnownDevice {
        std::string name;
        uint32_t type { 0 };
        uint64_t seen { 0 };
    };

    TokenProvider::Result token(std::string& out, bool force);
    void setStatus(Status);
    void log(const std::string&);
    void changed();

    // The dealer's side.
    void onConnection(const std::string& id);
    void onMessage(const DealerEnvelope&);
    bool onRequest(const DealerEnvelope&, const JsonValue& command);
    void onCluster(const ClusterUpdate&);
    void takeDevices(const Cluster&);
    void rememberDevice(const std::string& id, const KnownDevice&);

    // Commands.
    bool applyCommand(const std::string& endpoint, const JsonValue& command);
    bool transfer(const JsonValue& command);
    bool playCommand(const JsonValue& command);
    bool updateContext(const JsonValue& command);
    std::string preloadKey() const;
    uint64_t windowSignature() const;
    bool skipNext(const JsonValue& command);
    bool addToQueue(const JsonValue& command);
    bool setQueue(const JsonValue& command);
    bool setSleepTimerCommand(const JsonValue& command);
    // Applies a page command still waiting for its relay, so a queue edit starts from the queue
    // with it in.
    void settleOwnCommand();
    bool sendQueue(const std::vector<ContextTrack>& next, const char* what);
    // Where in m_order the tracks after the current one start.
    size_t nextOrderAt() const;
    void checkSleep();
    void readResumePoints();
    void writeResumePoint(bool force);
    bool setOptions(const JsonValue& command);
    bool sendOwnCommand(const std::string& endpoint, const std::string& json);
    void applyOwnCommand(const char* why, bool later);
    void checkOwnCommand();
    void checkTransferArrived();

    // The state.
    void becomeActive();
    void becomeInactive(bool notify);
    void loadContext(const ContextPages&, const std::string& wantUid, const std::string& wantUri, int64_t wantIndex);
    // False when the service didn't answer or the answer wasn't a context.
    bool resolveContextPages(ContextPages&);
    void buildOrder(bool keepCurrent);
    void loadCurrent(int64_t positionMs, bool play);
    bool advance(bool natural);
    void updateQueueState();
    void moreContextIfLow();
    void ensureMetadata();
    void watchPlayer();
    void ensureLiked();
    void markDirty(bool now = false);
    void flushPut();
    bool putState(PutReason);
    void probeCluster(const std::vector<uint8_t>& payload);
    std::string newId();

    Parts m_parts;
    Options m_options;
    Callbacks m_callbacks;
    ShapeProbe m_probe;
    TokenProvider m_tokens;
    ServiceResolver m_resolver;
    Spclient m_spclient;
    Dealer m_dealer;
    Status m_status { Status::Idle };
    uint64_t m_tokenRetryAt { 0 };
    uint32_t m_tokenBackoffMs { kFirstTokenBackoffMs };
    bool m_tokenRefused { false };
    // Dealer messages nothing handles, by uri kind.
    std::map<std::string, unsigned> m_messageKinds;
    bool m_registerPending { false };

    PlayerState m_state;
    std::vector<ContextTrack> m_context;
    std::vector<size_t> m_order;
    size_t m_orderAt { 0 };
    std::vector<ContextTrack> m_queue;
    std::string m_nextPageUrl;
    bool m_playingFromQueue { false };
    // The playing track came from a transfer and isn't in the context, so the context follows from its start.
    bool m_outsideContext { false };
    // Unix ms this device became active, for telling a takeover from a stale echo.
    uint64_t m_activatedAt { 0 };

    std::string m_lastCommandDevice;
    uint32_t m_lastCommandId { 0 };
    // Sender and message id of the last commands, with what each was answered.
    struct RecentCommand {
        std::string sender;
        uint32_t messageId;
        bool applied;
    };
    std::vector<RecentCommand> m_recent;

    bool m_putDirty { false };
    uint64_t m_nextPutAt { 0 };
    uint64_t m_putBlockedUntil { 0 };
    uint64_t m_positionLogAt { 0 };
    int m_puts { 0 };
    std::map<uint32_t, int> m_putsByReason;
    int m_commandsApplied { 0 };

    std::string m_activeDeviceId;
    std::vector<ClusterDevice> m_devices;
    // Every device's last real name and known type, by its id, by the second id the same entry
    // carried and by its deduplication id, for a cluster that leaves them out or carries the id as
    // the name, which is what another active device's cluster does for some speakers. At most
    // kMaxKnownDevices ids; the least recently seen go first.
    std::map<std::string, KnownDevice> m_knownDevices;
    uint64_t m_knownSerial { 0 };
    bool m_knownChanged { false };
    std::string m_namesSummary;
    uint64_t m_positionSerial { 0 };
    std::string m_namesUser;
    std::map<std::string, TrackInfo> m_tracks;
    std::map<std::string, int> m_metadataTries;
    std::map<std::string, uint64_t> m_metadataRetryAt;
    std::map<std::string, bool> m_liked;
    std::map<std::string, uint64_t> m_likedRetryAt;
    uint64_t m_pageRetryAt { 0 };
    int m_putRefusals { 0 };
    // The player failed in a way that may pass: play loads the track again.
    bool m_reloadOnPlay { false };

    std::string m_notice;
    int m_skipsInRow { 0 };
    std::string m_failedPlayback;
    std::string m_preloadedFor;
    // The window the last lookup pass found nothing left to ask for, so the next passes skip it until it changes.
    uint64_t m_metadataSignature { 0 };
    bool m_metadataSettled { false };
    uint64_t m_likedSignature { 0 };
    bool m_likedSettled { false };
    std::string m_likedCheckedUri;
    bool m_homePaused { false };
    // The page's command sent through connect-state and waiting to come back.
    std::string m_ownEndpoint;
    std::string m_ownKey;
    std::string m_ownJson;
    uint64_t m_ownDeadline { 0 };
    bool m_ownApplyFailed { false };
    // The ones applied here after connect-state took them, by commandKey, whose relays may still come.
    std::vector<std::pair<std::string, uint64_t>> m_late;
    // The page's transfer to this device, taken by connect-state and waiting to arrive.
    bool m_transferWaiting { false };
    uint64_t m_transferDeadline { 0 };
    int m_ownSent { 0 };
    int m_ownApplied { 0 };
    int m_sleepMinutes { 0 };
    std::string m_remoteTrackUri;
    bool m_remotePaused { false };
    // Episode uri to its resume point in ms, the account's own.
    std::map<std::string, int64_t> m_resumePoints;
    uint64_t m_resumeReadAt { 0 };
    bool m_resumeRead { false };
    uint64_t m_resumeWrittenAt { 0 };
    std::string m_resumeWrittenFor;
    int64_t m_resumeWrittenMs { -1 };

public:
    // For the tests: commands the page sent through connect-state, and those applied here instead.
    int ownCommandsSent() const { return m_ownSent; }
    int ownCommandsAppliedHere() const { return m_ownApplied; }
    int resumeWrites() const { return m_resumeWrites; }
    int transfersAsked() const { return m_transfersAsked; }
    // CONNECT_VIDEO_SHAPE=1: the video flags of the last message that named the track.
    TrackFlags trackFlags(const std::string& uri) const { return m_probe.flagsFor(uri); }

private:
    int m_resumeWrites { 0 };
    int m_transfersAsked { 0 };
};

const char* connectStatusName(ConnectDevice::Status);

} // namespace App
