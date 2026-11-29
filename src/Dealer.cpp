#include "Dealer.h"

#include "AppName.h"
#include "Base64.h"
#include "Gzip.h"

#include <algorithm>
#include <cstring>
#include <strings.h>

namespace App {

namespace {

bool decodePayload(const JsonValue& value, std::vector<uint8_t>& out)
{
    if (value.isString())
        return base64Decode(value.string(), out);
    if (value.isArray()) {
        out.clear();
        for (auto& item : value.items()) {
            double number = item.number(-1);
            if (item.type() != JsonValue::Type::Number || number < 0 || number > 255 || number != static_cast<int>(number))
                return false;
            out.push_back(static_cast<uint8_t>(number));
        }
        return true;
    }
    return false;
}

bool inflateIfGzip(DealerEnvelope& envelope, std::string& error)
{
    std::string encoding = envelope.header("Transfer-Encoding");
    if (encoding.empty())
        return true;
    if (strcasecmp(encoding.c_str(), "gzip") != 0) {
        error = "unknown transfer encoding";
        return false;
    }
    std::vector<uint8_t> inflated;
    if (!gunzip(envelope.payload.data(), envelope.payload.size(), inflated)) {
        error = "bad gzip, or past the size limit";
        return false;
    }
    envelope.payload = std::move(inflated);
    return true;
}

} // namespace

std::string DealerEnvelope::header(const char* name) const
{
    for (auto& entry : headers) {
        if (strcasecmp(entry.first.c_str(), name) == 0)
            return entry.second;
    }
    return { };
}

bool parseDealerEnvelope(const std::string& text, DealerEnvelope& out, std::string& error)
{
    out = DealerEnvelope();
    JsonValue root;
    JsonLimits limits;
    limits.maxBytes = kMaxWebSocketMessage;
    if (!parseJson(text, root, limits, &error))
        return false;
    if (!root.isObject() || !root["type"].isString()) {
        error = "no type";
        return false;
    }
    const std::string& type = root["type"].string();
    for (auto& header : root["headers"].members()) {
        if (header.second.isString())
            out.headers.emplace_back(header.first, header.second.string());
    }
    if (type == "ping") {
        out.type = DealerEnvelope::Type::Ping;
        return true;
    }
    if (type == "pong") {
        out.type = DealerEnvelope::Type::Pong;
        return true;
    }
    if (type == "message") {
        out.type = DealerEnvelope::Type::Message;
        out.uri = root["uri"].string();
        auto& payloads = root["payloads"];
        if (payloads.items().size() > 1) {
            error = "more than one payload";
            return false;
        }
        if (payloads.items().size() == 1) {
            // An inline JSON payload is a kind nothing here listens to; it's left empty.
            auto& payload = payloads.items()[0];
            if (payload.isString() || payload.isArray()) {
                if (!decodePayload(payload, out.payload)) {
                    error = "a payload that doesn't decode";
                    return false;
                }
                return inflateIfGzip(out, error);
            }
        }
        return true;
    }
    if (type == "request") {
        out.type = DealerEnvelope::Type::Request;
        out.uri = root["message_ident"].string();
        out.key = root["key"].string();
        if (out.key.empty()) {
            error = "a request with no key";
            return false;
        }
        auto& payload = root["payload"];
        if (payload["compressed"].isString()) {
            if (!decodePayload(payload["compressed"], out.payload)) {
                error = "a request payload that doesn't decode";
                return false;
            }
            return inflateIfGzip(out, error);
        }
        if (payload.isObject()) {
            // The command itself, not wrapped. It's read again from the text by whoever gets it.
            out.payload.clear();
            return true;
        }
        error = "a request with no payload";
        return false;
    }
    out.type = DealerEnvelope::Type::Other;
    out.uri = type;
    return true;
}

const char* dealerStatusName(Dealer::Status status)
{
    switch (status) {
    case Dealer::Status::Idle: return "idle";
    case Dealer::Status::Waiting: return "waiting";
    case Dealer::Status::Open: return "open";
    }
    return "";
}

Dealer::Dealer(TlsConnector& connector, Clock& clock, Random& random, Callbacks callbacks)
    : m_connector(connector)
    , m_clock(clock)
    , m_random(random)
    , m_callbacks(std::move(callbacks))
{
}

Dealer::~Dealer()
{
    stop();
}

void Dealer::log(const std::string& line)
{
    if (m_callbacks.log)
        m_callbacks.log(line);
}

void Dealer::start()
{
    if (m_status != Status::Idle)
        return;
    m_status = Status::Waiting;
    m_retryAt = m_clock.monotonicMs();
    m_backoffMs = kFirstDealerBackoffMs;
}

void Dealer::stop()
{
    if (m_socket)
        m_socket->close();
    m_socket.reset();
    m_status = Status::Idle;
    m_connectionId.clear();
}

void Dealer::lose(const std::string& why)
{
    log("dealer: lost, " + why + ", again in " + std::to_string(m_backoffMs) + " ms");
    if (m_socket)
        m_socket->close();
    m_socket.reset();
    m_connectionId.clear();
    m_status = Status::Waiting;
    m_retryAt = m_clock.monotonicMs() + m_backoffMs;
    m_backoffMs = m_backoffMs >= kMaxDealerBackoffMs / 2 ? kMaxDealerBackoffMs : m_backoffMs * 2;
    if (m_callbacks.lost)
        m_callbacks.lost(why);
}

void Dealer::connect()
{
    std::string host;
    uint16_t port = 0;
    if (!m_callbacks.endpoint || !m_callbacks.endpoint(host, port)) {
        lose("no dealer host");
        return;
    }
    std::string token;
    auto result = m_callbacks.token ? m_callbacks.token(token, m_forceToken) : TokenProvider::Result::Unavailable;
    if (result != TokenProvider::Result::Ok) {
        lose(std::string("no token, ") + tokenResultName(result));
        return;
    }
    m_forceToken = false;
    ++m_connects;
    log("dealer: connecting, attempt " + std::to_string(m_connects));
    std::string error;
    auto stream = m_connector.connect(host, port, kDealerConnectTimeoutMs, error);
    if (!stream) {
        lose("connect failed: " + error);
        return;
    }
    auto socket = std::make_unique<WebSocket>(m_clock, m_random);
    // The token goes in the URL; it never goes to the log.
    bool opened = socket->open(std::move(stream), host, "/?access_token=" + token, { { "User-Agent", kServiceName } },
        kDealerConnectTimeoutMs, error);
    if (!token.empty())
        token.assign(token.size(), '\0');
    if (!opened) {
        if (socket->status() == 401 || socket->status() == 403)
            m_forceToken = true;
        lose("upgrade failed: " + error);
        return;
    }
    m_socket = std::move(socket);
    m_status = Status::Open;
    uint64_t now = m_clock.monotonicMs();
    m_lastPongAt = now;
    m_nextPingAt = now + kDealerPingMs;
    log("dealer: open");
}

void Dealer::reply(const std::string& key, bool success)
{
    if (!m_socket)
        return;
    std::string text = "{\"type\":\"reply\",\"key\":";
    jsonAppendString(text, key);
    text += success ? ",\"payload\":{\"success\":true}}" : ",\"payload\":{\"success\":false}}";
    m_socket->sendText(text);
}

void Dealer::handle(const std::string& text)
{
    DealerEnvelope envelope;
    std::string error;
    if (!parseDealerEnvelope(text, envelope, error)) {
        log("dealer: dropped a frame of " + std::to_string(text.size()) + " bytes: " + error);
        // A request that can't be read still gets its failure back, when its key can be found.
        JsonValue root;
        if (parseJson(text, root) && root["type"].string() == "request" && !root["key"].string().empty())
            reply(root["key"].string(), false);
        return;
    }
    switch (envelope.type) {
    case DealerEnvelope::Type::Pong:
        m_lastPongAt = m_clock.monotonicMs();
        return;
    case DealerEnvelope::Type::Ping:
        if (m_socket)
            m_socket->sendText("{\"type\":\"pong\"}");
        return;
    case DealerEnvelope::Type::Other:
        log("dealer: a frame of type " + envelope.uri.substr(0, 32) + ", ignored");
        return;
    case DealerEnvelope::Type::Message:
        if (envelope.uri.compare(0, strlen(kConnectionIdUri), kConnectionIdUri) == 0) {
            std::string id = envelope.header("Spotify-Connection-Id");
            if (id.empty())
                id = envelope.uri.substr(strlen(kConnectionIdUri));
            if (id.empty()) {
                log("dealer: a connection message with no id");
                return;
            }
            if (id == m_connectionId)
                return;
            log(std::string("dealer: connection id ") + (m_connectionId.empty() ? "set" : "changed") + ", " + std::to_string(id.size()) + " bytes");
            m_connectionId = id;
            m_backoffMs = kFirstDealerBackoffMs;
            if (m_callbacks.connection)
                m_callbacks.connection(id);
            return;
        }
        if (m_callbacks.message)
            m_callbacks.message(envelope);
        return;
    case DealerEnvelope::Type::Request: {
        JsonValue root;
        JsonValue command;
        bool parsed;
        if (!envelope.payload.empty())
            parsed = parseJson(std::string(envelope.payload.begin(), envelope.payload.end()), command);
        else
            parsed = parseJson(text, root) && root["payload"].isObject() && (command = root["payload"], true);
        if (!parsed || !command.isObject()) {
            log("dealer: a request whose command isn't JSON, " + std::to_string(envelope.payload.size()) + " bytes");
            reply(envelope.key, false);
            return;
        }
        bool success = m_callbacks.request ? m_callbacks.request(envelope, command) : false;
        reply(envelope.key, success);
        return;
    }
    }
}

void Dealer::step(uint32_t waitMs)
{
    uint64_t now = m_clock.monotonicMs();
    if (m_status == Status::Idle)
        return;
    if (m_status == Status::Waiting) {
        if (now >= m_retryAt)
            connect();
        else
            m_clock.sleepMs(static_cast<uint32_t>(std::min<uint64_t>(waitMs, m_retryAt - now)));
        return;
    }
    // A pong that arrived during a long stall elsewhere is still in the socket, so read what's there, waiting 1 ms at most, before judging.
    while (m_socket) {
        std::string text;
        bool binary = false;
        auto result = m_socket->read(text, binary, 1);
        if (result == WebSocket::Read::Closed) {
            lose(m_socket->closeReason());
            return;
        }
        if (result == WebSocket::Read::Timeout)
            break;
        if (!binary)
            handle(text);
    }
    if (!m_socket)
        return;
    now = m_clock.monotonicMs();
    if (now - std::max(m_lastPongAt, m_socket->lastPongAt()) > kDealerDeadMs) {
        lose("no pong");
        return;
    }
    if (now >= m_nextPingAt) {
        m_nextPingAt = now + kDealerPingMs;
        if (!m_socket->sendText("{\"type\":\"ping\"}")) {
            lose("the ping didn't go out");
            return;
        }
    }
    uint64_t until = now + waitMs;
    while (m_socket) {
        uint64_t at = m_clock.monotonicMs();
        if (at >= until)
            break;
        std::string text;
        bool binary = false;
        auto result = m_socket->read(text, binary, static_cast<uint32_t>(std::min<uint64_t>(until - at, m_nextPingAt > at ? m_nextPingAt - at : 0)));
        if (result == WebSocket::Read::Closed) {
            lose(m_socket->closeReason());
            return;
        }
        if (result == WebSocket::Read::Timeout)
            break;
        if (binary) {
            log("dealer: a binary frame of " + std::to_string(text.size()) + " bytes, ignored");
            continue;
        }
        handle(text);
    }
}

} // namespace App
