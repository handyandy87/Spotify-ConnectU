// The pairing code: Spotify's OAuth device authorization flow (RFC 8628), for a phone that can't
// see the console on the network. A POST to kDeviceAuthorizeUrl gives a short code to type at
// spotify.com/pair, or a link for a QR, and a device code that stays here. A POST of the device code
// to kDeviceTokenUrl every interval answers authorization_pending until the code is approved, then
// gives an access token, which the access point takes as a login of auth type 3 with no user name.
//
// Runs on the network thread: step() sends at most one request when one is due and blocks on it.
// No answer, a 5xx or a 429 backs off and tries again, kDeviceCodeTries times in a row before it
// gives up with Error. The device code and the token are wiped once they're used or dropped, and the
// log gets each request's status and length, never a code or the token.
#pragma once

#include "Clock.h"
#include "HttpClient.h"
#include "PairingBlob.h"

#include <cstdint>
#include <functional>
#include <string>

namespace App {

inline constexpr const char* kDeviceAuthorizeUrl = "https://accounts.spotify.com/oauth2/device/authorize";
inline constexpr const char* kDeviceTokenUrl = "https://accounts.spotify.com/api/token";
// The scopes librespot asks for with the desktop client's id, all of which that id takes.
inline constexpr const char* kDeviceCodeScopes = "app-remote-control playlist-modify playlist-modify-private "
    "playlist-modify-public playlist-read playlist-read-collaborative playlist-read-private streaming ugc-image-upload "
    "user-follow-modify user-follow-read user-library-modify user-library-read user-modify user-modify-playback-state "
    "user-modify-private user-personalized user-read-birthdate user-read-currently-playing user-read-email "
    "user-read-play-history user-read-playback-position user-read-playback-state user-read-private "
    "user-read-recently-played user-top-read";
// The auth type the access point takes an OAuth access token as, AUTHENTICATION_SPOTIFY_TOKEN.
constexpr uint32_t kAuthTypeSpotifyToken = 3;
constexpr uint32_t kDeviceCodeTimeoutMs = 10000;
constexpr size_t kMaxDeviceCodeAnswer = 16 * 1024;
constexpr size_t kMaxUserCode = 32;
constexpr size_t kMaxDeviceCodeSecret = 512;
constexpr size_t kMaxDeviceCodeUrl = 256;
constexpr size_t kMaxAccessToken = 4096;
// The answer's interval and lifetime are clamped to these, in seconds. 5 s when it gives no interval.
constexpr uint32_t kMinPollSeconds = 1;
constexpr uint32_t kMaxPollSeconds = 60;
constexpr uint32_t kDefaultPollSeconds = 5;
constexpr uint32_t kSlowDownSeconds = 5;
constexpr uint32_t kMinCodeSeconds = 60;
constexpr uint32_t kMaxCodeSeconds = 3600;
// Requests in a row with no usable answer before it gives up, and the first wait, which doubles.
constexpr int kDeviceCodeTries = 4;
constexpr uint32_t kDeviceCodeBackoffMs = 2000;

class DeviceCode {
public:
    enum class Status { Idle, Requesting, Waiting, Expired, Error, Done };

    struct Callbacks {
        // The access token as a login, once it's approved. The callee takes the bytes.
        std::function<void(LoginMaterial&)> login;
        std::function<void(const std::string&)> log;
    };

    DeviceCode(HttpClient&, Clock&, std::string clientId, Callbacks);
    ~DeviceCode();

    // Asks for a new code, dropping any there was.
    void start();
    // Wipes the device code and goes back to Idle.
    void stop();
    void step();

    Status status() const { return m_status; }
    bool running() const { return m_status == Status::Requesting || m_status == Status::Waiting; }
    // Whether step() would send a request now, and so block on it.
    bool requestDue() const;
    // What the page shows while Waiting: the code to type, the page to type it at and the link with
    // the code in it. Empty otherwise.
    const std::string& userCode() const { return m_userCode; }
    const std::string& url() const { return m_url; }
    const std::string& link() const { return m_link; }
    // How long the code has left, 0 when it isn't Waiting.
    int64_t expiresInMs() const;
    uint32_t intervalMs() const { return m_intervalMs; }
    // Monotonic ms the next request goes at.
    uint64_t nextAt() const { return m_nextAt; }

private:
    void authorize();
    void poll();
    // No usable answer: back off, or give up after kDeviceCodeTries.
    void failed(const char* what);
    void finish(Status);
    void wipe();
    void log(const std::string&);

    HttpClient& m_http;
    Clock& m_clock;
    std::string m_clientId;
    Callbacks m_callbacks;
    Status m_status { Status::Idle };
    std::string m_deviceCode;
    std::string m_userCode;
    std::string m_url;
    std::string m_link;
    uint64_t m_expiresAt { 0 };
    uint64_t m_nextAt { 0 };
    uint32_t m_intervalMs { kDefaultPollSeconds * 1000 };
    int m_failures { 0 };
};

const char* deviceCodeStatusName(DeviceCode::Status);

} // namespace App
