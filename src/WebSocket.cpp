#include "WebSocket.h"

#include "Base64.h"
#include "Sha1.h"

#include <cctype>
#include <cstdlib>

namespace App {

namespace {

constexpr const char* kAcceptGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

std::string lower(std::string text)
{
    for (auto& c : text)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string trim(const std::string& text)
{
    size_t start = 0;
    size_t end = text.size();
    while (start < end && (text[start] == ' ' || text[start] == '\t'))
        ++start;
    while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r'))
        --end;
    return text.substr(start, end - start);
}

} // namespace

WsParse parseWsFrame(const uint8_t* data, size_t size, size_t maxPayload, WsFrame& out, size_t& consumed)
{
    if (size < 2)
        return WsParse::NeedMore;
    uint8_t first = data[0];
    uint8_t second = data[1];
    if (first & 0x70)
        return WsParse::Bad;
    uint8_t opcode = first & 0x0f;
    bool control = opcode >= 8;
    if (!(opcode <= 2 || (opcode >= 8 && opcode <= 10)))
        return WsParse::Bad;
    // A server never masks.
    if (second & 0x80)
        return WsParse::Bad;
    uint64_t length = second & 0x7f;
    size_t at = 2;
    if (length == 126) {
        if (size < 4)
            return WsParse::NeedMore;
        length = uint64_t(data[2]) << 8 | data[3];
        at = 4;
    } else if (length == 127) {
        if (size < 10)
            return WsParse::NeedMore;
        length = 0;
        for (int i = 0; i < 8; ++i)
            length = length << 8 | data[2 + i];
        at = 10;
        if (length >> 63)
            return WsParse::Bad;
    }
    if (control && (length > 125 || !(first & 0x80)))
        return WsParse::Bad;
    if (length > maxPayload)
        return WsParse::Bad;
    if (size - at < length)
        return WsParse::NeedMore;
    out.fin = first & 0x80;
    out.opcode = static_cast<WsOpcode>(opcode);
    out.payload.assign(data + at, data + at + length);
    consumed = at + static_cast<size_t>(length);
    return WsParse::Frame;
}

std::vector<uint8_t> encodeWsFrame(WsOpcode opcode, const uint8_t* payload, size_t size, const uint8_t mask[4])
{
    std::vector<uint8_t> out;
    out.reserve(size + 14);
    out.push_back(static_cast<uint8_t>(0x80 | static_cast<uint8_t>(opcode)));
    if (size < 126)
        out.push_back(static_cast<uint8_t>(0x80 | size));
    else if (size < 65536) {
        out.push_back(0x80 | 126);
        out.push_back(static_cast<uint8_t>(size >> 8));
        out.push_back(static_cast<uint8_t>(size));
    } else {
        out.push_back(0x80 | 127);
        for (int i = 7; i >= 0; --i)
            out.push_back(static_cast<uint8_t>(uint64_t(size) >> (8 * i)));
    }
    out.insert(out.end(), mask, mask + 4);
    for (size_t i = 0; i < size; ++i)
        out.push_back(payload[i] ^ mask[i & 3]);
    return out;
}

std::string webSocketAccept(const std::string& key)
{
    std::string joined = key + kAcceptGuid;
    auto digest = Sha1::digest(reinterpret_cast<const uint8_t*>(joined.data()), joined.size());
    return base64Encode(digest.data(), digest.size());
}

WebSocket::WebSocket(Clock& clock, Random& random, size_t maxMessage)
    : m_clock(clock)
    , m_random(random)
    , m_maxMessage(maxMessage)
{
}

WebSocket::~WebSocket()
{
    if (m_stream)
        m_stream->close();
}

void WebSocket::drop(const std::string& reason)
{
    if (m_closeReason.empty())
        m_closeReason = reason;
    if (m_stream)
        m_stream->close();
    m_stream.reset();
    m_in.clear();
    m_partial.clear();
    m_inMessage = false;
}

bool WebSocket::open(std::unique_ptr<TcpStream> stream, const std::string& host, const std::string& target,
    const std::vector<std::pair<std::string, std::string>>& headers, uint32_t timeoutMs, std::string& error)
{
    m_stream = std::move(stream);
    m_in.clear();
    m_partial.clear();
    m_inMessage = false;
    m_status = 0;
    m_closeReason.clear();
    if (!m_stream) {
        error = "no stream";
        return false;
    }
    uint8_t nonce[16];
    if (!m_random.fill(nonce, sizeof(nonce))) {
        error = "no randomness for the key";
        drop(error);
        return false;
    }
    std::string key = base64Encode(nonce, sizeof(nonce));
    std::string request = "GET " + target + " HTTP/1.1\r\nHost: " + host + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: " + key + "\r\nSec-WebSocket-Version: 13\r\n";
    for (auto& header : headers)
        request += header.first + ": " + header.second + "\r\n";
    request += "\r\n";
    if (!m_stream->write(reinterpret_cast<const uint8_t*>(request.data()), request.size())) {
        error = "the upgrade request didn't go out";
        drop(error);
        return false;
    }
    uint64_t deadline = m_clock.monotonicMs() + timeoutMs;
    std::string answer;
    size_t end = std::string::npos;
    uint8_t buffer[2048];
    while ((end = answer.find("\r\n\r\n")) == std::string::npos) {
        if (answer.size() > kMaxUpgradeAnswer) {
            error = "the upgrade answer is too long";
            drop(error);
            return false;
        }
        uint64_t now = m_clock.monotonicMs();
        if (now >= deadline) {
            error = "no upgrade answer in time";
            drop(error);
            return false;
        }
        int got = m_stream->read(buffer, sizeof(buffer), static_cast<uint32_t>(deadline - now));
        if (got < 0) {
            error = "closed during the upgrade";
            drop(error);
            return false;
        }
        answer.append(reinterpret_cast<const char*>(buffer), got);
    }
    m_in.assign(answer.begin() + end + 4, answer.end());
    answer.resize(end);
    size_t lineEnd = answer.find("\r\n");
    std::string statusLine = answer.substr(0, lineEnd);
    if (statusLine.compare(0, 5, "HTTP/") != 0 || statusLine.find(' ') == std::string::npos) {
        error = "not an HTTP answer";
        drop(error);
        return false;
    }
    m_status = atoi(statusLine.c_str() + statusLine.find(' ') + 1);
    if (m_status != 101) {
        error = "status " + std::to_string(m_status);
        drop(error);
        return false;
    }
    std::string accept;
    bool upgrade = false;
    size_t at = lineEnd == std::string::npos ? answer.size() : lineEnd + 2;
    while (at < answer.size()) {
        size_t next = answer.find("\r\n", at);
        if (next == std::string::npos)
            next = answer.size();
        std::string line = answer.substr(at, next - at);
        at = next + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos)
            continue;
        std::string name = lower(trim(line.substr(0, colon)));
        std::string value = trim(line.substr(colon + 1));
        if (name == "sec-websocket-accept")
            accept = value;
        else if (name == "upgrade" && lower(value) == "websocket")
            upgrade = true;
    }
    if (!upgrade || accept != webSocketAccept(key)) {
        error = upgrade ? "wrong accept key" : "no Upgrade: websocket";
        drop(error);
        return false;
    }
    m_lastPongAt = m_clock.monotonicMs();
    return true;
}

bool WebSocket::sendFrame(WsOpcode opcode, const uint8_t* data, size_t size)
{
    if (!m_stream)
        return false;
    uint8_t mask[4];
    if (!m_random.fill(mask, sizeof(mask))) {
        drop("no randomness for a mask");
        return false;
    }
    auto frame = encodeWsFrame(opcode, data, size, mask);
    if (!m_stream->write(frame.data(), frame.size())) {
        drop("a write failed");
        return false;
    }
    return true;
}

bool WebSocket::sendText(const std::string& text)
{
    return sendFrame(WsOpcode::Text, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool WebSocket::sendPing()
{
    return sendFrame(WsOpcode::Ping, nullptr, 0);
}

void WebSocket::close(uint16_t code)
{
    if (!m_stream)
        return;
    uint8_t payload[2] = { static_cast<uint8_t>(code >> 8), static_cast<uint8_t>(code) };
    sendFrame(WsOpcode::Close, payload, sizeof(payload));
    drop("closed by us");
}

WebSocket::Read WebSocket::read(std::string& message, bool& binary, uint32_t waitMs)
{
    message.clear();
    binary = false;
    uint64_t deadline = m_clock.monotonicMs() + waitMs;
    uint8_t buffer[8192];
    while (m_stream) {
        WsFrame frame;
        size_t consumed = 0;
        WsParse parsed = parseWsFrame(m_in.data(), m_in.size(), m_maxMessage, frame, consumed);
        if (parsed == WsParse::Bad) {
            drop("a frame that breaks the rules");
            break;
        }
        if (parsed == WsParse::Frame) {
            m_in.erase(m_in.begin(), m_in.begin() + consumed);
            switch (frame.opcode) {
            case WsOpcode::Ping:
                sendFrame(WsOpcode::Pong, frame.payload.data(), frame.payload.size());
                continue;
            case WsOpcode::Pong:
                m_lastPongAt = m_clock.monotonicMs();
                continue;
            case WsOpcode::Close: {
                uint16_t code = frame.payload.size() >= 2 ? uint16_t(frame.payload[0] << 8 | frame.payload[1]) : 1005;
                sendFrame(WsOpcode::Close, frame.payload.data(), frame.payload.size() >= 2 ? 2 : 0);
                drop("the server closed with " + std::to_string(code));
                return Read::Closed;
            }
            case WsOpcode::Text:
            case WsOpcode::Binary:
                if (m_inMessage) {
                    drop("a new message inside a fragmented one");
                    return Read::Closed;
                }
                m_partial.assign(frame.payload.begin(), frame.payload.end());
                m_partialBinary = frame.opcode == WsOpcode::Binary;
                m_inMessage = !frame.fin;
                break;
            case WsOpcode::Continuation:
                if (!m_inMessage || m_partial.size() + frame.payload.size() > m_maxMessage) {
                    drop(m_inMessage ? "a message past the limit" : "a continuation with no message");
                    return Read::Closed;
                }
                m_partial.append(frame.payload.begin(), frame.payload.end());
                m_inMessage = !frame.fin;
                break;
            }
            if (!m_inMessage) {
                message = std::move(m_partial);
                m_partial.clear();
                binary = m_partialBinary;
                return Read::Message;
            }
            continue;
        }
        uint64_t now = m_clock.monotonicMs();
        if (now >= deadline)
            return Read::Timeout;
        int got = m_stream->read(buffer, sizeof(buffer), static_cast<uint32_t>(deadline - now));
        if (got < 0) {
            drop("the connection dropped");
            break;
        }
        if (!got)
            return Read::Timeout;
        m_in.insert(m_in.end(), buffer, buffer + got);
    }
    return Read::Closed;
}

} // namespace App
