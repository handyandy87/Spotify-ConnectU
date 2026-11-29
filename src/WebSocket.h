// A WebSocket client (RFC 6455) over any TcpStream, which for the dealer is a TLS one: the upgrade
// request and its check, masked frames out, and frames in put back together into messages. Pings
// from the server get their pong at once and a close gets its close back. Server frames that are
// masked, use reserved bits, or break the control frame rules end the connection, and so does a
// message past maxMessage.
#pragma once

#include "Clock.h"
#include "Net.h"
#include "Random.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace App {

constexpr size_t kMaxWebSocketMessage = 2 * 1024 * 1024;
constexpr size_t kMaxUpgradeAnswer = 16 * 1024;

enum class WsOpcode : uint8_t { Continuation = 0, Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };

struct WsFrame {
    bool fin { false };
    WsOpcode opcode { WsOpcode::Text };
    std::vector<uint8_t> payload;
};

enum class WsParse { NeedMore, Frame, Bad };

// One server frame from the front of the bytes: Frame with consumed set, NeedMore when the bytes
// stop inside it, Bad when it breaks the rules for a frame from a server or its payload is past
// maxPayload.
WsParse parseWsFrame(const uint8_t* data, size_t size, size_t maxPayload, WsFrame& out, size_t& consumed);

// A client frame, final, masked with the key.
std::vector<uint8_t> encodeWsFrame(WsOpcode, const uint8_t* payload, size_t size, const uint8_t mask[4]);

// What Sec-WebSocket-Accept has to say for the key.
std::string webSocketAccept(const std::string& key);

class WebSocket {
public:
    enum class Read { Message, Timeout, Closed };

    WebSocket(Clock&, Random&, size_t maxMessage = kMaxWebSocketMessage);
    ~WebSocket();

    // The upgrade on a stream that is already open, for host and target ("/?access_token=..."),
    // with the headers given. False with error set when the answer isn't a 101 with the right
    // accept key; status() then holds the HTTP status the server gave, 0 with none.
    bool open(std::unique_ptr<TcpStream>, const std::string& host, const std::string& target,
        const std::vector<std::pair<std::string, std::string>>& headers, uint32_t timeoutMs, std::string& error);

    // Up to waitMs for a whole text or binary message. Closed when the connection ended, with
    // closeReason() saying how.
    Read read(std::string& message, bool& binary, uint32_t waitMs);

    bool sendText(const std::string&);
    bool sendPing();
    // Sends a close frame and drops the stream.
    void close(uint16_t code = 1000);

    bool isOpen() const { return m_stream != nullptr; }
    int status() const { return m_status; }
    const std::string& closeReason() const { return m_closeReason; }
    // When the last pong came, monotonic ms.
    uint64_t lastPongAt() const { return m_lastPongAt; }

private:
    bool sendFrame(WsOpcode, const uint8_t* data, size_t size);
    void drop(const std::string& reason);

    Clock& m_clock;
    Random& m_random;
    size_t m_maxMessage;
    std::unique_ptr<TcpStream> m_stream;
    std::vector<uint8_t> m_in;
    std::string m_partial;
    bool m_inMessage { false };
    bool m_partialBinary { false };
    int m_status { 0 };
    std::string m_closeReason;
    uint64_t m_lastPongAt { 0 };
};

} // namespace App
