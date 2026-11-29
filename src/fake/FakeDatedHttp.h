// An HTTP client that stamps each answer with a Date from a server clock that runs ahead of the test's
// console clock, as a real server's does, in whole seconds. With an inner client it passes the request on
// and stamps what comes back; without one it answers 200 with nothing else.

#pragma once

#include "FakeClock.h"
#include "HttpClient.h"

#include <ctime>
#include <string>
#include <vector>

namespace App {

inline std::string fakeHttpDate(uint64_t unixMs)
{
    time_t seconds = static_cast<time_t>(unixMs / 1000);
    tm parts { };
    gmtime_r(&seconds, &parts);
    char text[64];
    strftime(text, sizeof(text), "%a, %d %b %Y %H:%M:%S GMT", &parts);
    return text;
}

class FakeDatedHttp : public HttpClient {
public:
    FakeDatedHttp(FakeClock& console, int64_t serverAheadMs, HttpClient* inner = nullptr)
        : m_console(console)
        , m_ahead(serverAheadMs)
        , m_inner(inner)
    {
    }

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        urls.push_back(request.url);
        // The request takes rttMs and the server stamps it halfway.
        m_console.advance(rttMs / 2);
        uint64_t serverNow = static_cast<uint64_t>(static_cast<int64_t>(m_console.unixMs()) + m_ahead);
        bool answered = true;
        if (m_inner)
            answered = m_inner->perform(request, response);
        else {
            response = HttpClientResponse();
            response.status = status;
        }
        if (answered && dated)
            response.headers.emplace_back("Date", fakeHttpDate(serverNow));
        if (answered && !age.empty())
            response.headers.emplace_back("Age", age);
        m_console.advance(rttMs - rttMs / 2);
        return answered;
    }

    int status { 200 };
    uint32_t rttMs { 0 };
    bool dated { true };
    std::string age;
    std::vector<std::string> urls;

private:
    FakeClock& m_console;
    int64_t m_ahead;
    HttpClient* m_inner;
};

} // namespace App
