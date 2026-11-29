// ServerClock: the Date parser, the window an answer narrows, and the client and clock around it,
// against a console clock that is 6 s behind. Every time in here is made up.

#include "ServerClock.h"
#include "check.h"
#include "fake/FakeClock.h"
#include "fake/FakeDatedHttp.h"

#include <string>
#include <vector>

using namespace App;

namespace {

void dates()
{
    int64_t seconds = 0;
    check(parseHttpDate("Thu, 01 Jan 1970 00:00:00 GMT", seconds) && seconds == 0, "the epoch parses");
    check(parseHttpDate("Tue, 08 Oct 2026 12:34:56 GMT", seconds) && seconds == 1791462896, "a 2026 date parses", std::to_string(seconds));
    check(parseHttpDate("Sat, 29 Feb 2028 23:59:59 GMT", seconds) && seconds == 1835481599, "a leap day parses", std::to_string(seconds));
    check(!parseHttpDate("", seconds) && !parseHttpDate("2026-10-08T12:34:56Z", seconds) && !parseHttpDate("Tue, 08 Oct 2026 12:34:56 UTC", seconds)
            && !parseHttpDate("Tue, 08 Foo 2026 12:34:56 GMT", seconds) && !parseHttpDate("Tue, 08 Oct 2026 25:34:56 GMT", seconds)
            && !parseHttpDate("Tue, 0x Oct 2026 12:34:56 GMT", seconds),
        "text that is not an HTTP date is refused");
}

void window()
{
    ServerClock server;
    std::vector<std::string> logs;
    server.setLog([&](const std::string& line) { logs.push_back(line); });
    check(!server.known() && server.offsetMs() == 0, "nothing is known before an answer");
    uint64_t base = 1791462896000ull;
    check(!server.observe("junk", base, base, 1), "a Date that doesn't parse is refused");
    check(!server.observe(fakeHttpDate(1000000), 1000000, 1000000, 1), "a Date before 2020 is refused");
    check(!server.observe(fakeHttpDate(base), base, base + kServerTimeMaxRttMs + 1, 1), "an answer that took too long is refused");
    check(!server.known(), "and none of them is taken");
    // The console is 6 s behind: it reads 12:34:50.300 when the server's time is 12:34:56.300.
    uint64_t consoleAt = base - 6000 + 300;
    check(server.observe(fakeHttpDate(consoleAt + 6000), consoleAt, consoleAt, 100), "an answer is taken");
    check(server.known() && server.widthMs() == 1000 - 1 + 0, "it leaves a window a second wide", std::to_string(server.widthMs()));
    check(logs.size() == 1 && logs[0].find("clock: console unix " + std::to_string(consoleAt / 1000) + " s vs server " + std::to_string((consoleAt + 6000) / 1000) + " s, offset ") == 0,
        "the first answer logs both times and the offset", logs.empty() ? "" : logs[0]);
    int64_t wrongBy = server.offsetMs() - 6000;
    check(wrongBy >= -500 && wrongBy <= 500, "the middle of the window is within half a second", std::to_string(wrongBy));
    // Answers through the next second tighten it: before the second turns the window's low edge climbs, and after
    // it the high edge falls.
    for (uint64_t at = consoleAt; at < consoleAt + 1400; at += 40)
        server.observe(fakeHttpDate(at + 6000), at, at, 100 + (at - consoleAt));
    wrongBy = server.offsetMs() - 6000;
    check(server.widthMs() <= 80 && wrongBy >= -40 && wrongBy <= 40, "answers 40 ms apart across a second turn put the offset within 40 ms", std::to_string(wrongBy) + " in " + std::to_string(server.widthMs()));
    check(logs.size() == 2 && logs[1].find("clock: server time settled, offset ") == 0, "and the log says it settled once", std::to_string(logs.size()));
    // One stale answer (a cache's Date, a minute old) leaves the window alone.
    int64_t before = server.offsetMs();
    uint64_t later = consoleAt + 2000;
    server.observe(fakeHttpDate(later + 6000 - 60000), later, later, 3000);
    check(server.offsetMs() == before, "one answer that disagrees is left out");
    // The server's clock steps 10 s: three answers in a row start the window over.
    for (int i = 0; i < 3; ++i)
        server.observe(fakeHttpDate(later + 16000), later, later, 3000);
    int64_t moved = server.offsetMs() - 16000;
    check(moved >= -500 && moved <= 500, "three that agree with each other and not the window start it over", std::to_string(moved));
}

void clients()
{
    FakeClock console(1791462896000ull - 6000 + 300);
    ServerClock server;
    CorrectedClock corrected(console, server, true);
    CorrectedClock observed(console, server, false);
    check(corrected.unixMs() == console.unixMs() && corrected.unixOffsetMs() == 0, "before an answer the clock is the console's");
    FakeDatedHttp inner(console, 6000);
    TimedHttpClient timed(inner, console, server);
    HttpClientRequest request;
    HttpClientResponse response;
    request.url = "https://login5.spotify.com/v3/login";
    check(timed.perform(request, response) && response.status == 200, "a request passes through");
    check(server.known(), "a spotify.com answer's Date is taken");
    for (int i = 0; i < 30; ++i) {
        console.advance(37);
        request.url = "https://spclient.wg.spotify.com:443/connect-state/v1/devices/x";
        timed.perform(request, response);
    }
    int64_t wrongBy = static_cast<int64_t>(corrected.unixMs()) - static_cast<int64_t>(console.unixMs() + 6000);
    check(wrongBy >= -40 && wrongBy <= 40, "the corrected clock matches the server within 40 ms", std::to_string(wrongBy));
    check(corrected.unixOffsetMs() > 5900 && corrected.unixOffsetMs() < 6100, "and says its offset", std::to_string(corrected.unixOffsetMs()));
    check(observed.unixMs() == console.unixMs() && observed.unixOffsetMs() == 0, "with apply off it reads as the console's");
    check(corrected.monotonicMs() == console.monotonicMs(), "the monotonic time is left alone");

    // A 6 s offset with 400 ms round trips still lands within the round trip.
    FakeClock slowConsole(1791462896000ull - 6000);
    ServerClock slowServer;
    CorrectedClock slowCorrected(slowConsole, slowServer, true);
    FakeDatedHttp slowInner(slowConsole, 6000);
    slowInner.rttMs = 400;
    TimedHttpClient slowTimed(slowInner, slowConsole, slowServer);
    for (int i = 0; i < 40; ++i) {
        slowConsole.advance(61);
        slowTimed.perform(request, response);
    }
    wrongBy = static_cast<int64_t>(slowCorrected.unixMs()) - static_cast<int64_t>(slowConsole.unixMs() + 6000);
    check(wrongBy >= -200 && wrongBy <= 200, "with 400 ms round trips it is within 200 ms", std::to_string(wrongBy));

    // What is left out.
    FakeClock other(1791462896000ull);
    ServerClock none;
    FakeDatedHttp quiet(other, 0);
    TimedHttpClient timedQuiet(quiet, other, none);
    request.url = "https://i.scdn.co/image/x";
    timedQuiet.perform(request, response);
    request.url = "https://notspotify.com/x";
    timedQuiet.perform(request, response);
    quiet.age = "30";
    request.url = "https://spclient.wg.spotify.com:443/x";
    timedQuiet.perform(request, response);
    quiet.age = "";
    quiet.dated = false;
    timedQuiet.perform(request, response);
    check(!none.known(), "other hosts, cached answers and answers with no Date are left out");
    quiet.dated = true;
    quiet.status = 404;
    timedQuiet.perform(request, response);
    check(none.known(), "an error answer from the service still has its Date");
}

} // namespace

int main()
{
    dates();
    window();
    clients();
    printf("%s\n", failures ? "some failed" : "all passed");
    return failures ? 1 : 0;
}
