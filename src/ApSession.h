// The session with the access point: picks one from apresolve, does the handshake and the login,
// keeps the connection alive, and connects again when it drops. Everything but the attempt runs on
// the thread that calls step(). With an executor in the options, an attempt runs on its
// Row::ApSignIn thread and step() only starts it and picks up how it went, so the caller's other
// work (mDNS, the dealer) never waits on a sign-in. Without one, step() runs the attempt itself and
// blocks until it's done or its timeouts run out.
//
// One attempt runs at a time. A signIn() with the same credential while one runs joins it; one with
// another credential cancels it, and the next attempt starts once it has ended. close() and the
// destructor cancel the attempt and wait for it, which takes at most the rest of a connect
// (kConnectTimeoutMs) or a resolve, since the handshake and the login look at the cancel between
// reads of up to a second.
//
// An attempt is the TCP connect (kConnectTimeoutMs), the handshake (kHandshakeTimeoutMs) and the
// wait for the login's answer (kLoginTimeoutMs). A refused connect, a timeout, a server that
// doesn't speak the protocol, a bad signature on its DH value or TryAnotherAP moves to the next
// access point, up to kAttemptsPerRound; after that it waits, 1 s the first time and twice as long
// each time after, up to kMaxBackoffMs, and starts a new round. A refusal with a retry delay waits
// at least that long, up to kMaxServerDelayS, before the next attempt. Any other login refusal stops
// it and says why.
//
// Once signed in, the server pings about once a minute and gets its ping back at once as the pong,
// and a pong ack has to come back within kPongAckTimeoutMs. Nothing at all from the server in
// kPingTimeoutMs, no ack, a closed socket or a bad MAC drops the connection, and it signs in again
// with the reusable credential from the welcome. Any packet counts, not only a ping, and the limit is
// cspot's, past the two minutes a ping can take.
//
// The log has the first ping of each connection with its time since the welcome, a line every
// kPingLogEvery pings after that, the packets each connection got by type when it goes, and a line
// when step() wasn't called for kStepGapLogMs, which is how long the socket went unread.

#pragma once

#include "ApProtocol.h"
#include "ApResolve.h"
#include "Clock.h"
#include "Executor.h"
#include "HttpClient.h"
#include "Net.h"
#include "PairingBlob.h"
#include "Random.h"
#include "Shannon.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace App {

constexpr uint32_t kConnectTimeoutMs = 5000;
constexpr uint32_t kHandshakeTimeoutMs = 10000;
constexpr uint32_t kLoginTimeoutMs = 10000;
constexpr uint32_t kWriteTimeoutMs = 5000;
constexpr int kAttemptsPerRound = 6;
constexpr uint32_t kFirstBackoffMs = 1000;
constexpr uint32_t kMaxBackoffMs = 60000;
// A connection that closes sooner than this after the welcome waits, doubling each time, before the next sign-in.
constexpr uint64_t kShortSessionMs = 10000;
// The most of an APLoginFailed retry delay that's honored, in seconds.
constexpr int32_t kMaxServerDelayS = 600;
// No packet from the server in this long and the connection counts as gone.
constexpr uint32_t kPingTimeoutMs = 125000;
constexpr int kPingLogEvery = 10;
constexpr uint32_t kStepGapLogMs = 5000;
constexpr uint32_t kPongAckTimeoutMs = 20000;
// The receive window the player's sockets get, so later streams over this socket aren't held to 8 KB.
constexpr int kApReceiveBuffer = 128 * 1024;
constexpr size_t kMaxProductInfo = 16 * 1024;
// Ours, not the service's: the server said the client is too old.
constexpr uint32_t kUpgradeRequired = 1000;

class ApSession {
public:
    enum class Status {
        // No credential.
        Idle,
        // Working through access points.
        Connecting,
        // Signed in.
        Ready,
        // A round failed; the next starts at retryAt().
        Waiting,
        // A login refusal that trying again won't fix, in refusal().
        Failed,
    };

    struct Options {
        // The pairing's device id, which goes in the login's system info.
        std::string deviceId;
        uint32_t platform { 8 };
        // The server's RSA modulus; empty for the access point's own. The tests give their own.
        std::vector<uint8_t> serverModulus;
        // A fixed DH private key for the tests; empty takes one from random each attempt.
        std::vector<uint8_t> dhPrivateKey;
        // Where an attempt runs: on the executor's ApSignIn row, or inside step() when null.
        Executor* executor { nullptr };
    };

    struct Callbacks {
        std::function<void(Status)> status;
        // The reusable credential from a welcome, with the account's user name, for the store.
        std::function<void(const LoginMaterial&)> credential;
        // Every packet but the keepalive ones, once signed in. Without one they're dropped and
        // logged with their length.
        std::function<void(uint8_t cmd, const std::vector<uint8_t>& payload)> packet;
        std::function<void(const std::string&)> log;
    };

    ApSession(TcpConnector&, HttpClient&, Clock&, Random&, Options, Callbacks);
    ~ApSession();

    // Starts signing in with the login, which is moved out of. Any connection there was goes.
    void signIn(LoginMaterial& login);
    // One attempt when it's connecting, the wait when it's waiting, and up to waitMs reading the
    // socket when it's signed in.
    void step(uint32_t waitMs);
    // Drops the connection and the credential, back to Idle.
    void close();
    // A packet to the server. False when it isn't signed in or the write failed.
    bool send(uint8_t cmd, const std::vector<uint8_t>& payload);

    Status status() const { return m_status; }
    // The account's canonical user name once signed in.
    const std::string& userName() const { return m_login.userName; }
    // Two letters from the CountryCode packet, empty until it comes.
    const std::string& country() const { return m_country; }
    // The <type> from ProductInfo ("premium" for a Premium account), empty until it comes.
    const std::string& productType() const { return m_productType; }
    const std::string& productInfo() const { return m_productInfo; }
    uint32_t refusal() const { return m_refusal; }
    uint64_t retryAt() const { return m_retryAt; }
    // Ends a wait between sign-in attempts now. Nothing happens in any other status.
    void retryNow();
    int attempts() const { return m_attempts; }
    // Whether an attempt is running on the sign-in thread.
    bool attemptRunning() const { return m_running != nullptr; }
    const ApResolver& resolver() const { return m_resolver; }

private:
    enum class Outcome { Welcome, Refused, Upgrade, Transport, Timeout, Protocol, BadSignature, Canceled };
    struct Connection;
    struct Attempt;

    std::shared_ptr<Attempt> newAttempt();
    void startAttempt();
    void runAttempt(Attempt&);
    void finishAttempt(Attempt&);
    void dropAttempt(const char* why);
    Outcome handshake(Connection&, Attempt&, uint64_t deadline);
    Outcome login(Connection&, Attempt&, uint64_t deadline);
    bool readExact(Connection&, Attempt&, uint8_t* out, size_t size, uint64_t deadline);
    void handlePacket(uint8_t cmd, const std::vector<uint8_t>& payload);
    void lost(const char* why);
    std::string packetSummary() const;
    void setStatus(Status);
    void log(const std::string&);

    TcpConnector& m_connector;
    Clock& m_clock;
    Random& m_random;
    Options m_options;
    Callbacks m_callbacks;
    ApResolver m_resolver;
    std::unique_ptr<Connection> m_connection;
    // The attempt on the sign-in thread, null when none runs.
    std::shared_ptr<Attempt> m_running;
    LoginMaterial m_login;
    Status m_status { Status::Idle };
    int m_attempts { 0 };
    uint32_t m_backoffMs { kFirstBackoffMs };
    uint32_t m_shortBackoffMs { kFirstBackoffMs };
    uint64_t m_retryAt { 0 };
    uint32_t m_refusal { 0 };
    uint64_t m_pingDeadline { 0 };
    uint64_t m_pongAckDeadline { 0 };
    // This connection's: when the welcome came, the pings answered, the last step and the packets by type.
    uint64_t m_readyAt { 0 };
    int m_pings { 0 };
    uint64_t m_lastPingAt { 0 };
    uint64_t m_lastStepAt { 0 };
    std::map<uint8_t, unsigned> m_packetCounts;
    std::string m_country;
    std::string m_productType;
    std::string m_productInfo;
};

const char* apStatusName(ApSession::Status);

} // namespace App
