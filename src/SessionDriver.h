// The driver with the service behind it: the zeroconf pairing, the access point session and the
// stored credential, all on the network thread, which calls startNetwork() once, then stepNetwork()
// until it stops. The engine thread only reads the snapshot and the events and hands over commands.
//
// A start with a stored credential signs in with it, and the pairing server runs either way, so a
// phone can still take over. A good addUser moves Pairing to Connecting and signs in with the login
// it carried; the welcome moves Connecting to Idle and its reusable credential goes to
// credentials.bin when persistent login is on. A refusal that pairing again could fix forgets the
// stored credential and goes back to Pairing with the reason on the pairing screen; one that it
// couldn't stays in Error with the reason. When no access point answers, it shows Error and tries
// again by itself. forgetAccount drops the session, wipes the file and goes back to Pairing.
//
// The page's pairWithCode, while nothing is signed in, runs the DeviceCode: the snapshot's
// pairingCode shows the code to type at spotify.com/pair, and the approved code's token signs in
// the same way a phone's login does. A welcome, forgetAccount or the page's stop ends it.
//
// With a TlsConnector and a Player in Parts and Options::connect on, a session that comes up goes on
// to the ConnectDevice: a login5 token from the welcome's credential, the dealer and the device list.
// Connecting then lasts until the device is on the list. The page's state follows the device's
// player, its commands go to the device on the network thread, and its snapshot gets the track, the
// queue, the account's other devices and which tracks are liked. When login5 refuses the credential,
// the access point signs in again once with it; a second refusal forgets it and goes back to
// Pairing. Without them, Idle comes with the session and the player's commands are refused.
//
// The access point's attempts run on the executor's ApSignIn thread when Parts has one, so mDNS,
// the pairing server and the dealer keep running on the network thread through a reconnect. So do
// the pairing code's requests, one at a time, and the driver leaves the code alone until one ends.
//
// With an executor and Parts::catalogHttp, the page's catalog calls run on the catalog row, one at
// a time, with an HTTP client, a login5 token and an spclient of their own, and the answer goes
// into the event queue from there. A pause or next on the network thread no longer waits behind a
// slow search. The row works from copies of what it needs from the session (the credential, the
// country, the playing track) taken when the request is handed over.
//
// An access point drop under a signed-in page is quiet: the state, the device, the dealer and the
// player stay, the session signs in again from the welcome's credential, and the page's state reads
// "reconnecting" so it shows a chip on the view it's on. The dealer reconnecting on its own does the
// same until the device is back on the list. Only a refused credential, or no access point for
// kQuietReconnectMs, moves the page to the reconnect or pairing screen.

#pragma once

#include "AppDriver.h"
#include "ApSession.h"
#include "Catalog.h"
#include "Lyrics.h"
#include "ConnectDevice.h"
#include "CredentialStore.h"
#include "DeviceCode.h"
#include "Pairing.h"
#include "State.h"
#include "Video.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace App {

// Page commands waiting for the network thread.
constexpr size_t kMaxPendingCommands = 32;
// The page's catalog requests waiting for the network thread, which answers one a step.
constexpr size_t kMaxPendingCatalog = 8;
// The snapshot states the page's commands are taken in: the device is up, and the player may be
// waiting on audio or skipping an unavailable track.
inline bool takesCommands(const std::string& state)
{
    return state == "idle" || state == "playing" || state == "paused" || state == "buffering" || state == "unavailable";
}
// Catalog requests also go through the quiet reconnect, where they come back as an error.
inline bool takesCatalog(const std::string& state)
{
    return takesCommands(state) || state == "reconnecting";
}
// How long an access point drop stays quiet before the page shows the reconnect screen.
constexpr uint64_t kQuietReconnectMs = 60000;
// How long a start with a stored credential waits for mDNS to claim its name before signing in, and
// how often the console's address is checked for a link change.
constexpr uint64_t kSignInGraceMs = 3000;
constexpr uint64_t kAddressCheckMs = 5000;
// How often the mDNS counters go to the log while nothing is signed in.
constexpr uint64_t kMdnsStatsMs = 30000;
// How often the pairing code's time left goes to the page when nothing else about it changed.
constexpr uint64_t kPairCodeRefreshMs = 10000;

class SessionDriver : public AppDriver {
public:
    struct Parts {
        UdpMulticastSocket& udp;
        TcpListener& listener;
        TcpConnector& connector;
        HttpClient& http;
        Clock& clock;
        Random& random;
        Storage& storage;
        // Both or neither: without them there's no Connect device.
        TlsConnector* tls { nullptr };
        Player* player { nullptr };
        // Where the access point's attempts run; null runs them on the network thread.
        Executor* executor { nullptr };
        // A client only the catalog row uses. With it and an executor the page's catalog calls run
        // on the catalog row; without either they run on the network thread.
        HttpClient* catalogHttp { nullptr };
    };

    struct Options {
        bool persist { true };
        Pairing::Options pairing;
        // The device id is filled in from the pairing's.
        ApSession::Options session;
        bool connect { true };
        bool gzipPushes { true };
        bool updateContext { true };
        // Whether the playing track's lyrics are asked for.
        bool lyrics { true };
        // Whether a track's music video is looked for and offered. CONNECT_VIDEO=1.
        bool video { false };
        // Whether the page opens the video full screen. CONNECT_VIDEO_FULLSCREEN=0 turns it off.
        bool videoFullscreen { true };
        // CONNECT_VIDEO_SHAPE=1: logs the structure of a track's video marker and the key names of the
        // string maps on the tracks it receives. CONNECT_VIDEO_TYPES=1: announces video types too.
        bool videoShape { false };
        bool videoTypes { false };
        // Turns a video gid into a stream. The app leaves it empty, so no track is offered as a
        // video; the tests set it.
        VideoSource::Playable videoPlayable;
        // How long stopNetwork waits for a request on another row, which ends within one HTTP
        // timeout. The tests shorten it.
        uint64_t offThreadWaitMs { 30000 };
        // What the settings view shows: the quality, loudness and lyrics the app starts with, the
        // ones env.txt locks, and whether UI_SOUNDS=1 forces the sounds on.
        Biscotti::Connect::Settings settings;
        // Whether a change on the settings view is written to settings.txt.
        bool keepSettings { false };
        // Whether the catalog marks the parts that need the public Web API.
        bool webApi { false };
        // Whether the page's pairWithCode runs the device authorization flow.
        bool pairCode { true };
        // Whether the catalog row is used when Parts has what it needs. CONNECT_CATALOG_THREAD=0.
        bool catalogThread { true };
        std::string softwareVersion;
        // The console's address now, checked every kAddressCheckMs so mDNS follows a link change.
        std::function<std::string()> address;
    };

    SessionDriver(Parts, Options, std::function<void(const std::string&)> log);
    ~SessionDriver() override;

    // The network thread's side.
    void startNetwork();
    void stepNetwork(uint32_t waitMs);
    void stopNetwork();

    // The engine thread's side.
    void start() override { }
    void tick(uint64_t) override { }
    void pageReloaded() override { m_lyricsAgain = true; }
    bool command(const Biscotti::Connect::CommandRequest&) override;
    uint32_t catalog(const Biscotti::Connect::CatalogRequest&) override;
    Biscotti::Connect::Snapshot snapshot() override;
    std::string playbackState() override;
    // How many event bodies publishDevice has built, for the tests.
    size_t eventsBuilt() const { return m_eventsBuilt; }
    std::vector<Biscotti::Connect::Event> takeEvents() override;

    // For the tests and the probe, from the network thread.
    State state() const { return m_machine.state(); }
    const ApSession* session() const { return m_session.get(); }
    const Pairing* pairing() const { return m_pairing.get(); }
    const ConnectDevice* device() const { return m_device.get(); }
    const DeviceCode* deviceCode() const { return m_deviceCode.get(); }

private:
    void onLogin(LoginMaterial&);
    void onStatus(ApSession::Status);
    bool forget(const char* why);
    void signedOutRemotely();
    void commandFailed(Biscotti::Connect::Command, const char* reason, const char* how, const std::string& uri = std::string());
    void restartPairing();
    void makeSession();
    void setText(const std::string& pairingText, const std::string& error, int64_t retryInMs = 0);
    void log(const std::string&);
    bool connectOn() const;
    void startDevice();
    void onDeviceRefused();
    void syncDevice();
    void setReconnecting(bool on, const char* what);
    void checkQuietLimit();
    void signInStored();
    void watchLink();
    void applyPending();
    void answerCatalog();
    void makeCatalog();
    void resetCatalog();
    bool catalogOffThread() const;
    void catalogError(uint32_t id, const std::string& kind, const char* why);
    CatalogItem nowPlaying() const;
    void waitOffThread();
    void updateLyrics();
    void updateVideo();
    void logTrackShape(const char* field38);
    void applySettings();
    void updateAccount();
    void setLoginSaveFailed(bool failed);
    void pushLyricsState(const std::string& uri, const char* state);
    void publishDevice(bool positionTick);
    void stepPairCode();
    void stopPairCode(const char* why);
    void publishPairCode();

    Parts m_parts;
    Options m_options;
    std::function<void(const std::string&)> m_log;
    CredentialStore m_store;
    StateMachine m_machine;
    std::unique_ptr<Pairing> m_pairing;
    std::unique_ptr<ApSession> m_session;
    std::atomic<bool> m_forgetRequested { false };
    // Set by pageReloaded: the playing track's lyrics are asked for again, from the cache when kept.
    std::atomic<bool> m_lyricsAgain { false };
    std::atomic<bool> m_retryNowRequested { false };
    // The page's setSetting for the network thread: 0 for quality, -1 for the others when none is waiting.
    std::atomic<int> m_wantQuality { 0 };
    std::atomic<int> m_wantNormalize { -1 };
    std::atomic<int> m_wantLyrics { -1 };
    std::atomic<int> m_wantGamePad { -1 };
    std::atomic<bool> m_signedOut { false };
    // The page's last command that went through connect-state, for a failure that comes after it.
    Biscotti::Connect::Command m_ownCommand { Biscotti::Connect::Command::Play };
    std::string m_ownUri;
    // The page's pairWithCode for the network thread: 0 none, 1 start, 2 stop.
    std::atomic<int> m_pairCodeRequest { 0 };
    // Shared with the job on the sign-in row, which can outlive a stop that gave up waiting.
    std::shared_ptr<DeviceCode> m_deviceCode;
    // A login the pairing code gave, signed in with after the step that got it. The code's callback
    // holds it too.
    std::shared_ptr<LoginMaterial> m_pairCodeLogin { std::make_shared<LoginMaterial>() };
    // Whether the code's token went to the access point, and when the page last heard its time left.
    bool m_pairCodeSent { false };
    // Whether a step of the code is out on the sign-in row, and the status it started from.
    bool m_pairJobOut { false };
    DeviceCode::Status m_pairJobBefore { DeviceCode::Status::Idle };
    uint64_t m_pairCodeShownAt { 0 };
    std::unique_ptr<ConnectDevice> m_device;
    // The welcome's reusable credential, in memory for login5.
    LoginMaterial m_credential;
    bool m_signedInAgain { false };
    // When the access point dropped under a signed-in page, 0 when it didn't; and whether the page
    // shows the reconnecting chip.
    uint64_t m_quietSince { 0 };
    // Shown in place of the pairing server's line until the next sign-in. Network thread only.
    std::string m_pairingNote;
    // The stored credential until mDNS is up, when the app started, and the next address check.
    LoginMaterial m_storedLogin;
    uint64_t m_startedAt { 0 };
    uint64_t m_addressCheckAt { 0 };
    uint64_t m_mdnsStatsAt { 0 };
    bool m_reconnecting { false };
    // The sleep timer end the page last heard of.
    int64_t m_shownSleepAt { 0 };
    // The device's position serial the last position event carried.
    uint64_t m_shownPositionSerial { 0 };
    bool m_deviceChanged { false };
    size_t m_eventsBuilt { 0 };
    // The device's notice the page was last given as its error.
    std::string m_noticeShown;
    bool m_deviceRefused { false };
    std::string m_deviceId;
    uint64_t m_positionAt { 0 };
    std::vector<Biscotti::Connect::CommandRequest> m_pending;
    std::unique_ptr<Catalog> m_catalog;
    // What the catalog row owns, and the flags shared with the jobs it and the sign-in row run:
    // whether one is out, and whether the driver is stopping.
    struct CatalogSide;
    struct Off;
    std::shared_ptr<CatalogSide> m_catalogSide;
    std::shared_ptr<Off> m_off;
    std::vector<std::pair<uint32_t, Biscotti::Connect::CatalogRequest>> m_catalogPending;
    uint32_t m_lastCatalogId { 0 };
    // The track the page was last told about, when it became the playing one, whether its lyrics
    // were asked for, and an answer held until the next step shows the track didn't change under it.
    std::unique_ptr<LyricsSource> m_lyrics;
    std::string m_lyricsUri;
    uint64_t m_lyricsSince { 0 };
    bool m_lyricsAsked { false };
    // Asks after an error so far for this track, and when the next one is due.
    int m_lyricsRetries { 0 };
    uint64_t m_lyricsRetryAt { 0 };
    bool m_lyricsHeld { false };
    std::string m_lyricsHeldUri;
    LyricsSource::Result m_lyricsHeldResult;
    // The same for the playing track's video: the track asked about, when it became the playing
    // one, the answer, and the page's show (1) or stop (0) waiting for the network thread, -1 none.
    std::unique_ptr<VideoSource> m_video;
    std::string m_videoUri;
    uint64_t m_videoSince { 0 };
    bool m_videoAsked { false };
    // CONNECT_VIDEO_SHAPE: tracks seen, and whether the playing one has its flags line.
    size_t m_shapeTracks { 0 };
    bool m_shapeLogged { false };
    int m_videoRetries { 0 };
    uint64_t m_videoRetryAt { 0 };
    VideoSource::Result m_videoResult;
    std::atomic<int> m_videoWant { -1 };
    // When a command from the page last changed the playing track, and whether the playing track started some other way.
    uint64_t m_localTrackAt { 0 };
    bool m_videoAuto { false };

    std::mutex m_lock;
    Biscotti::Connect::Snapshot m_snapshot;
    // The snapshot's state without the reconnect chip over it. Under m_lock.
    std::string m_playback { "unpaired" };
    std::vector<Biscotti::Connect::Event> m_events;
};

} // namespace App
