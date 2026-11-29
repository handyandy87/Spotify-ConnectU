// A small HTTP/1.1 server for the pairing calls: one request per connection, answered and closed.
// It reads the request line, the headers and a body of Content-Length bytes (no chunked bodies),
// takes the query string and a form body as parameters, and holds a few connections at once on the
// thread that calls step(). Every limit is a field of Limits; a request over one gets its 4xx and
// the connection is closed.

#pragma once

#include "Clock.h"
#include "Net.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace App {

struct HttpRequest {
    std::string method;
    // The target's path, still percent-encoded.
    std::string path;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    // The query string's and the form body's fields, decoded; the body's win over the query's, and a
    // later one over an earlier one.
    std::map<std::string, std::string> params;
    Endpoint peer;

    // The first header of that name, any case, or empty.
    std::string header(const std::string& name) const;
};

struct HttpResponse {
    int status { 200 };
    std::string contentType { "application/json" };
    std::string body;
};

// Fields of an application/x-www-form-urlencoded string into out. False when a percent escape is
// broken.
bool parseForm(const std::string& text, std::map<std::string, std::string>& out);

class HttpServer {
public:
    struct Limits {
        // The request line and headers together.
        size_t maxHead = 8192;
        size_t maxBody = 16384;
        unsigned maxConnections = 4;
        // Open at once from one address, so one host's idle connections can't fill them all.
        unsigned maxPerPeer = 2;
        // From accept to the last byte of the request.
        uint32_t timeoutMs = 5000;
    };

    struct Stats {
        unsigned accepted { 0 };
        unsigned answered { 0 };
        unsigned refused { 0 };
        unsigned timedOut { 0 };
    };

    using Handler = std::function<HttpResponse(const HttpRequest&)>;
    using Log = std::function<void(const std::string&)>;

    HttpServer(TcpListener&, Clock&, Handler);
    HttpServer(TcpListener&, Clock&, Handler, Limits);

    // Listens on the port, or one the system picks for 0.
    bool start(uint16_t port);
    // Waits up to waitMs for a connection or data, and serves what is ready.
    void step(uint32_t waitMs);
    // Closes every connection and the listener.
    void stop();

    uint16_t port() const { return m_listener.port(); }
    size_t connections() const { return m_connections.size(); }
    const Stats& stats() const { return m_stats; }
    void setLog(Log log) { m_log = std::move(log); }

private:
    struct Connection {
        std::unique_ptr<TcpStream> stream;
        std::string buffer;
        uint64_t deadline { 0 };
        // Where the body starts and how long it is, once the head is in.
        size_t bodyAt { 0 };
        size_t bodySize { 0 };
        HttpRequest request;
    };

    // True when the connection is finished with, answered or refused.
    bool advance(Connection&);
    bool parseHead(Connection&, int& status);
    void respond(Connection&, const HttpResponse&);
    void refuse(Connection&, int status);
    void log(const std::string& line);

    TcpListener& m_listener;
    Clock& m_clock;
    Handler m_handler;
    Limits m_limits;
    Log m_log;
    std::vector<std::unique_ptr<Connection>> m_connections;
    Stats m_stats;
};

const char* httpReason(int status);

} // namespace App
