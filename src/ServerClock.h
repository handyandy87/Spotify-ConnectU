// The service's idea of the time, taken from the Date header of its answers, and a clock that applies it.
//
// A Date header has whole seconds, so one answer says the server's time lies in a one second window
// around when it came. Each answer narrows the window of how far the console's clock is off, and the
// middle of it is the offset. The window is widened a little as time passes for the console clock's
// drift. Answers that don't fit it three times in a row start the window over.

#pragma once

#include "Clock.h"
#include "HttpClient.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace App {

// Unix seconds of an HTTP date ("Tue, 08 Oct 2026 12:34:56 GMT"), false when the text isn't one.
bool parseHttpDate(const std::string& text, int64_t& seconds);

// Answers that took longer than this say too little to use.
constexpr uint64_t kServerTimeMaxRttMs = 3000;
// How far the console's clock is taken to wander, in parts per million, between two answers.
constexpr uint64_t kServerTimeDriftPpm = 100;
// Answers in a row that disagree with the window before it starts over.
constexpr int kServerTimeDisjointLimit = 3;
// The window is called settled at this width.
constexpr int64_t kServerTimeSettledMs = 250;

class ServerClock {
public:
    void setLog(std::function<void(const std::string&)> log);
    // The Date header of an answer, with the console's unix time in ms before the request went and
    // after the answer came, and its monotonic time at the end. False when the answer was no use.
    bool observe(const std::string& dateHeader, uint64_t sentMs, uint64_t receivedMs, uint64_t monotonicMs);
    bool known() const;
    // The server's time minus the console's, in ms. 0 until an answer has been taken.
    int64_t offsetMs() const;
    // How wide the window is, in ms. 0 until an answer has been taken.
    int64_t widthMs() const;

private:
    mutable std::mutex m_mutex;
    bool m_known { false };
    int64_t m_low { 0 };
    int64_t m_high { 0 };
    uint64_t m_at { 0 };
    int m_disjoint { 0 };
    bool m_settledLogged { false };
    std::function<void(const std::string&)> m_log;
};

// An HTTP client that passes everything on and gives the Date of an answer from spotify.com, or
// from a host ending in hostSuffix, to a ServerClock. An answer with an Age is a cache's and is left out.
class TimedHttpClient : public HttpClient {
public:
    TimedHttpClient(HttpClient& inner, const Clock& console, ServerClock& server, std::string hostSuffix = "spotify.com")
        : m_inner(inner)
        , m_console(console)
        , m_server(server)
        , m_hostSuffix(std::move(hostSuffix))
    {
    }
    bool perform(const HttpClientRequest&, HttpClientResponse&) override;

private:
    HttpClient& m_inner;
    const Clock& m_console;
    ServerClock& m_server;
    std::string m_hostSuffix;
};

// The console's clock with the server's offset added to its unix time. With apply false it reads
// as the console's own and only the ServerClock watches.
class CorrectedClock : public Clock {
public:
    CorrectedClock(Clock& console, const ServerClock& server, bool apply)
        : m_console(console)
        , m_server(server)
        , m_apply(apply)
    {
    }
    uint64_t monotonicMs() const override { return m_console.monotonicMs(); }
    uint64_t unixMs() const override;
    void sleepMs(uint32_t ms) override { m_console.sleepMs(ms); }
    int64_t unixOffsetMs() const override { return m_apply ? m_server.offsetMs() : 0; }

private:
    Clock& m_console;
    const ServerClock& m_server;
    bool m_apply;
};

} // namespace App
