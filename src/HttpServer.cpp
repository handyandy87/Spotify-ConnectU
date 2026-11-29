#include "HttpServer.h"

namespace App {

namespace {

constexpr size_t kReadChunk = 2048;
// How long step() naps when connections are open but none had anything.
constexpr uint32_t kIdleMs = 10;

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

bool sameText(const std::string& a, const std::string& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i]))
            return false;
    }
    return true;
}

int hexValue(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

bool decode(const std::string& text, size_t from, size_t to, std::string& out)
{
    out.clear();
    for (size_t i = from; i < to; ++i) {
        char c = text[i];
        if (c == '+') {
            out += ' ';
        } else if (c == '%') {
            if (i + 2 >= to)
                return false;
            int high = hexValue(text[i + 1]);
            int low = hexValue(text[i + 2]);
            if (high < 0 || low < 0)
                return false;
            out += static_cast<char>(high << 4 | low);
            i += 2;
        } else {
            out += c;
        }
    }
    return true;
}

std::string trim(const std::string& text)
{
    size_t start = text.find_first_not_of(" \t");
    if (start == std::string::npos)
        return { };
    size_t end = text.find_last_not_of(" \t");
    return text.substr(start, end - start + 1);
}

} // namespace

const char* httpReason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Error";
    }
}

std::string HttpRequest::header(const std::string& name) const
{
    for (const auto& [key, value] : headers) {
        if (sameText(key, name))
            return value;
    }
    return { };
}

bool parseForm(const std::string& text, std::map<std::string, std::string>& out)
{
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('&', at);
        if (end == std::string::npos)
            end = text.size();
        if (end > at) {
            size_t equals = text.find('=', at);
            if (equals == std::string::npos || equals > end)
                equals = end;
            std::string key;
            std::string value;
            if (!decode(text, at, equals, key) || !decode(text, equals < end ? equals + 1 : end, end, value))
                return false;
            out[key] = value;
        }
        at = end + 1;
    }
    return true;
}

HttpServer::HttpServer(TcpListener& listener, Clock& clock, Handler handler)
    : HttpServer(listener, clock, std::move(handler), Limits())
{
}

HttpServer::HttpServer(TcpListener& listener, Clock& clock, Handler handler, Limits limits)
    : m_listener(listener)
    , m_clock(clock)
    , m_handler(std::move(handler))
    , m_limits(limits)
{
}

void HttpServer::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

bool HttpServer::start(uint16_t port)
{
    if (!m_listener.listen(port)) {
        log("http: can't listen on port " + std::to_string(port));
        return false;
    }
    log("http: listening on port " + std::to_string(m_listener.port()));
    return true;
}

void HttpServer::stop()
{
    for (auto& connection : m_connections)
        connection->stream->close();
    m_connections.clear();
    m_listener.close();
}

void HttpServer::respond(Connection& connection, const HttpResponse& response)
{
    std::string out = "HTTP/1.1 " + std::to_string(response.status) + " " + httpReason(response.status) + "\r\n";
    if (!response.body.empty() || response.status == 200)
        out += "Content-Type: " + response.contentType + "\r\n";
    out += "Content-Length: " + std::to_string(response.body.size()) + "\r\nConnection: close\r\n\r\n" + response.body;
    connection.stream->write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
    connection.stream->close();
}

void HttpServer::refuse(Connection& connection, int status)
{
    ++m_stats.refused;
    log("http: " + connection.stream->peer().address + " refused with " + std::to_string(status) + " after "
        + std::to_string(connection.buffer.size()) + " bytes");
    HttpResponse response;
    response.status = status;
    response.contentType = "text/plain";
    response.body = std::string(httpReason(status)) + "\n";
    respond(connection, response);
}

bool HttpServer::parseHead(Connection& connection, int& status)
{
    status = 400;
    size_t end = connection.buffer.find("\r\n\r\n");
    if (end == std::string::npos) {
        status = connection.buffer.size() > m_limits.maxHead ? 431 : 0;
        return false;
    }
    if (end + 4 > m_limits.maxHead) {
        status = 431;
        return false;
    }
    auto& request = connection.request;
    size_t lineEnd = connection.buffer.find("\r\n");
    std::string line = connection.buffer.substr(0, lineEnd);
    size_t first = line.find(' ');
    size_t second = first == std::string::npos ? std::string::npos : line.find(' ', first + 1);
    if (second == std::string::npos
        || (line.compare(second + 1, std::string::npos, "HTTP/1.1") && line.compare(second + 1, std::string::npos, "HTTP/1.0")))
        return false;
    request.method = line.substr(0, first);
    std::string target = line.substr(first + 1, second - first - 1);
    if (request.method.empty() || target.empty() || target[0] != '/')
        return false;
    size_t question = target.find('?');
    request.path = target.substr(0, question);
    if (question != std::string::npos && !parseForm(target.substr(question + 1), request.params))
        return false;

    size_t at = lineEnd + 2;
    while (at < end) {
        size_t next = connection.buffer.find("\r\n", at);
        std::string header = connection.buffer.substr(at, next - at);
        size_t colon = header.find(':');
        if (colon == std::string::npos || colon == 0)
            return false;
        request.headers.emplace_back(header.substr(0, colon), trim(header.substr(colon + 1)));
        at = next + 2;
    }
    if (!request.header("Transfer-Encoding").empty()) {
        status = 501;
        return false;
    }
    std::string length = request.header("Content-Length");
    size_t size = 0;
    if (!length.empty()) {
        if (length.size() > 9 || length.find_first_not_of("0123456789") != std::string::npos)
            return false;
        size = std::stoul(length);
    } else if (request.method == "POST") {
        status = 411;
        return false;
    }
    if (size > m_limits.maxBody) {
        status = 413;
        return false;
    }
    connection.bodyAt = end + 4;
    connection.bodySize = size;
    status = 0;
    return true;
}

bool HttpServer::advance(Connection& connection)
{
    uint8_t chunk[kReadChunk];
    int got = connection.stream->read(chunk, sizeof(chunk), 0);
    if (got < 0) {
        connection.stream->close();
        return true;
    }
    if (got > 0)
        connection.buffer.append(reinterpret_cast<const char*>(chunk), static_cast<size_t>(got));

    if (!connection.bodyAt) {
        int status;
        if (!parseHead(connection, status)) {
            if (status) {
                refuse(connection, status);
                return true;
            }
        }
    }
    if (connection.bodyAt) {
        size_t have = connection.buffer.size() - connection.bodyAt;
        if (have > connection.bodySize) {
            // More than it said: no pipelining here, so it's a broken request.
            refuse(connection, 400);
            return true;
        }
        if (have == connection.bodySize) {
            auto& request = connection.request;
            request.body = connection.buffer.substr(connection.bodyAt);
            request.peer = connection.stream->peer();
            std::string type = request.header("Content-Type");
            if (!request.body.empty() && (type.empty() || sameText(type.substr(0, 33), "application/x-www-form-urlencoded"))
                && !parseForm(request.body, request.params)) {
                refuse(connection, 400);
                return true;
            }
            auto response = m_handler(request);
            ++m_stats.answered;
            respond(connection, response);
            return true;
        }
    }
    if (m_clock.monotonicMs() >= connection.deadline) {
        ++m_stats.timedOut;
        refuse(connection, 408);
        return true;
    }
    return false;
}

void HttpServer::step(uint32_t waitMs)
{
    auto stream = m_listener.accept(m_connections.empty() ? waitMs : 0);
    if (stream) {
        ++m_stats.accepted;
        auto connection = std::make_unique<Connection>();
        connection->stream = std::move(stream);
        connection->deadline = m_clock.monotonicMs() + m_limits.timeoutMs;
        unsigned fromPeer = 0;
        std::string address = connection->stream->peer().address;
        for (const auto& open : m_connections)
            if (open->stream->peer().address == address)
                ++fromPeer;
        if (m_connections.size() >= m_limits.maxConnections || fromPeer >= m_limits.maxPerPeer)
            refuse(*connection, 503);
        else
            m_connections.push_back(std::move(connection));
    }
    size_t before = 0;
    for (const auto& connection : m_connections)
        before += connection->buffer.size();
    size_t open = m_connections.size();
    for (size_t i = 0; i < m_connections.size();) {
        if (advance(*m_connections[i]))
            m_connections.erase(m_connections.begin() + static_cast<long>(i));
        else
            ++i;
    }
    size_t after = 0;
    for (const auto& connection : m_connections)
        after += connection->buffer.size();
    if (!stream && open && open == m_connections.size() && before == after)
        m_clock.sleepMs(waitMs < kIdleMs ? waitMs : kIdleMs);
}

} // namespace App
