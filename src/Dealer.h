// The dealer: the WebSocket the service pushes cluster changes and the phone's commands down, at
// wss://<dealer host>/?access_token=<login5 token>. Every frame is JSON text with a type:
//
// | type | from | what |
// |---|---|---|
// | message | server | uri, headers, payloads: zero or one, a base64 string (or bytes as an array of numbers), gzip when the headers say Transfer-Encoding: gzip |
// | request | server | message_ident, key, headers, payload.compressed: base64 of a JSON command, gzip the same way; or payload as the command itself |
// | ping, pong | client, server | {"type":"ping"} every kDealerPingMs, and the pong it gets back |
// | reply | client | {"type":"reply","key":...,"payload":{"success":true or false}}, once per request |
//
// The first message after the upgrade is hm://pusher/v1/connections/<id>, with the id in its
// Spotify-Connection-Id header. Every connect-state PUT carries that id, and a new one, after a
// reconnect or when the server changes it, means registering again.
//
// No pong for kDealerDeadMs, a closed socket or a broken frame drops the connection. Connecting
// again waits kFirstDealerBackoffMs the first time and twice as long each time after, up to
// kMaxDealerBackoffMs, and asks for the host and a token again, a new token when the last upgrade
// got a 401. Everything runs on the thread that calls step().
#pragma once

#include "Clock.h"
#include "Json.h"
#include "Login5.h"
#include "Net.h"
#include "Random.h"
#include "WebSocket.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace App {

constexpr uint32_t kDealerConnectTimeoutMs = 10000;
constexpr uint32_t kDealerPingMs = 30000;
constexpr uint32_t kDealerDeadMs = 40000;
constexpr uint32_t kFirstDealerBackoffMs = 1000;
constexpr uint32_t kMaxDealerBackoffMs = 60000;
inline constexpr const char* kConnectionIdUri = "hm://pusher/v1/connections/";

struct DealerEnvelope {
    enum class Type { Message, Request, Ping, Pong, Other };
    Type type { Type::Other };
    // A message's uri or a request's message_ident.
    std::string uri;
    std::vector<std::pair<std::string, std::string>> headers;
    // A message's payload, or a request's command JSON as text, decoded and inflated.
    std::vector<uint8_t> payload;
    // A request's key, to reply with.
    std::string key;

    // The header's value, the name matched without case, or empty.
    std::string header(const char* name) const;
};

// One dealer frame. False with error set when it isn't a JSON object with a type, or a payload
// doesn't decode: bad base64, more than one payload, bad gzip, or past kMaxInflated.
bool parseDealerEnvelope(const std::string& text, DealerEnvelope& out, std::string& error);

class Dealer {
public:
    enum class Status { Idle, Waiting, Open };

    struct Callbacks {
        // The host and port to connect to. False when there is none to be had now.
        std::function<bool(std::string& host, uint16_t& port)> endpoint;
        // The token for the URL, a new one when force is set.
        std::function<TokenProvider::Result(std::string& token, bool force)> token;
        // A new connection id, after a connect or when the server changes it.
        std::function<void(const std::string& id)> connection;
        std::function<void(const DealerEnvelope&)> message;
        // A command; true when it was applied. The reply goes back from what it says.
        std::function<bool(const DealerEnvelope&, const JsonValue& command)> request;
        // The connection went, and why.
        std::function<void(const std::string& why)> lost;
        std::function<void(const std::string&)> log;
    };

    Dealer(TlsConnector&, Clock&, Random&, Callbacks);
    ~Dealer();

    // Connects at the next step, and again whenever the connection goes, until stop().
    void start();
    void stop();
    // A connect when one is due, else up to waitMs reading the socket.
    void step(uint32_t waitMs);

    Status status() const { return m_status; }
    const std::string& connectionId() const { return m_connectionId; }
    uint64_t retryAt() const { return m_retryAt; }
    int connects() const { return m_connects; }

private:
    void connect();
    void handle(const std::string& text);
    void lose(const std::string& why);
    void reply(const std::string& key, bool success);
    void log(const std::string&);

    TlsConnector& m_connector;
    Clock& m_clock;
    Random& m_random;
    Callbacks m_callbacks;
    std::unique_ptr<WebSocket> m_socket;
    Status m_status { Status::Idle };
    std::string m_connectionId;
    uint64_t m_retryAt { 0 };
    uint32_t m_backoffMs { kFirstDealerBackoffMs };
    uint64_t m_nextPingAt { 0 };
    uint64_t m_lastPongAt { 0 };
    bool m_forceToken { false };
    int m_connects { 0 };
};

const char* dealerStatusName(Dealer::Status);

} // namespace App
