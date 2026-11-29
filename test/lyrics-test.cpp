// Lyrics: the parser against invented answers for each sync type, its limits, a fuzz, the events'
// JSON, and LyricsSource's outcomes and memory cache against a fake spclient. Every line and name in
// here is made up.

#include "Json.h"
#include "Lyrics.h"
#include "Spclient.h"
#include "check.h"
#include "fake/FakeClock.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace App;

namespace {

const std::string kTrackA = "spotify:track:0000000000000000000001";
const std::string kTrackB = "spotify:track:0000000000000000000002";

std::string line(const std::string& start, const std::string& words)
{
    std::string out = "{";
    if (!start.empty())
        out += "\"startTimeMs\":" + start + ",";
    out += "\"endTimeMs\":\"0\",\"words\":";
    jsonAppendString(out, words);
    out += ",\"syllables\":[]}";
    return out;
}

std::string answer(const char* syncType, const std::vector<std::string>& lines, const char* provider = "Invented Lyrics Ltd")
{
    std::string out = "{\"lyrics\":{\"syncType\":\"";
    out += syncType;
    out += "\",\"lines\":[";
    for (size_t i = 0; i < lines.size(); ++i)
        out += (i ? "," : "") + lines[i];
    out += "],\"provider\":\"InventedCo\",\"providerLyricsId\":\"12345\",\"providerDisplayName\":\"";
    out += provider;
    out += "\",\"syncLyricsUri\":\"\",\"isDenseTypeface\":false,\"alternatives\":[],\"language\":\"en\",\"isRtlLanguage\":false,"
           "\"capStatus\":\"NONE\"},\"colors\":{\"background\":-9013642,\"text\":-16777216,\"highlightText\":-1},\"hasVocalRemoval\":false}";
    return out;
}

void testSyncTypes()
{
    Lyrics lyrics;
    check(parseLyrics(answer("LINE_SYNCED", { line("\"500\"", "First line here"), line("\"3200\"", "Second line here"), line("4100", "") }), lyrics)
            && lyrics.sync == LyricsSync::Line && lyrics.lines.size() == 3 && lyrics.lines[1].startMs == 3200 && lyrics.lines[2].startMs == 4100
            && lyrics.lines[2].words.empty() && lyrics.provider == "Invented Lyrics Ltd" && lyrics.language == "en" && !lyrics.rtl,
        "line-synced: times as strings and numbers, an empty break line kept, the provider's display name");
    check(parseLyrics(answer("UNSYNCED", { line("\"0\"", "Just words"), line("\"0\"", "More words") }), lyrics) && lyrics.sync == LyricsSync::Unsynced
            && lyrics.lines.size() == 2 && lyrics.lines[1].words == "More words",
        "unsynced: plain lines");
    check(parseLyrics(answer("LINE_SYNCED", { line("\"9000\"", "Later"), line("\"1000\"", "Sooner"), line("\"5000\"", "Middle") }), lyrics)
            && lyrics.sync == LyricsSync::Line && lyrics.lines[0].words == "Sooner" && lyrics.lines[2].words == "Later",
        "line-synced lines out of order are put in time order");
    check(parseLyrics(answer("LINE_SYNCED", { line("\"1000\"", "Timed"), line("", "Not timed") }), lyrics) && lyrics.sync == LyricsSync::Unsynced
            && lyrics.lines[0].startMs == 0,
        "a line-synced answer with a line missing its time reads as unsynced");
    check(parseLyrics(answer("SYLLABLE_SYNCED", { line("\"1000\"", "One"), line("\"2000\"", "Two") }), lyrics) && lyrics.sync == LyricsSync::Line,
        "a sync type it doesn't know, with times on every line, follows the clock");
    check(parseLyrics(answer("LINE_SYNCED", { line("\"0\"", "\xe2\x99\xaa"), line("\"60000\"", " ") }), lyrics) && lyrics.sync == LyricsSync::None
            && lyrics.lines.empty(),
        "an instrumental (only music notes and spaces) is none");
    check(parseLyrics(answer("LINE_SYNCED", { }), lyrics) && lyrics.sync == LyricsSync::None, "no lines is none");
    check(parseLyrics(answer("LINE_SYNCED", { line("\"1000\"", "A f***ing loud line"), line("\"2000\"", "\xe2\x99\xaa") }), lyrics)
            && lyrics.lines[0].words == "A f***ing loud line" && lyrics.lines[1].words == "\xe2\x99\xaa",
        "lines are kept as the service sends them, masked words and notes too");
    check(parseLyrics("{\"lyrics\":{\"syncType\":\"UNSYNCED\",\"lines\":[{\"words\":\"x\"}],\"provider\":\"Fallback\"}}", lyrics)
            && lyrics.provider == "Fallback",
        "the provider id stands in when there is no display name");
    check(parseLyrics("{\"lyrics\":{\"syncType\":\"UNSYNCED\",\"lines\":[{\"words\":\"x\"}],\"isRtlLanguage\":true,\"language\":\"he\"}}", lyrics)
            && lyrics.rtl && lyrics.language == "he",
        "right to left is carried");
}

void testRefusals()
{
    Lyrics lyrics;
    check(!parseLyrics("", lyrics), "empty text is not an answer");
    check(!parseLyrics("[]", lyrics), "an array is not an answer");
    check(!parseLyrics("{\"colors\":{}}", lyrics), "no lyrics object is not an answer");
    check(!parseLyrics("{\"lyrics\":", lyrics), "cut text is not an answer");
    check(!parseLyrics(std::string(kLyricsMaxBody + 1, ' '), lyrics), "text over the limit is refused");
}

void testBounds()
{
    std::vector<std::string> many;
    for (size_t i = 0; i < kLyricsMaxLines + 50; ++i)
        many.push_back(line("\"" + std::to_string(i * 100) + "\"", "w"));
    Lyrics lyrics;
    check(parseLyrics(answer("LINE_SYNCED", many), lyrics) && lyrics.lines.size() == kLyricsMaxLines, "lines past the cap are left out",
        std::to_string(lyrics.lines.size()));
    std::string longLine;
    for (int i = 0; i < 300; ++i)
        longLine += "\xc3\xa9";
    check(parseLyrics(answer("UNSYNCED", { line("\"0\"", longLine) }), lyrics) && lyrics.lines[0].words.size() <= kLyricsMaxLineBytes
            && lyrics.lines[0].words.size() % 2 == 0,
        "a long line is cut at a character boundary", std::to_string(lyrics.lines[0].words.size()));
    check(parseLyrics(answer("LINE_SYNCED", { line("\"-50\"", "Before zero"), line("\"99999999999\"", "Way past") }), lyrics)
            && lyrics.sync == LyricsSync::Unsynced,
        "times out of range read as unsynced");
    check(parseLyrics(answer("LINE_SYNCED", { line("\"1000\"", "x") }, std::string(500, 'p').c_str()), lyrics)
            && lyrics.provider.size() == kLyricsMaxProviderBytes,
        "the provider name is capped");
    check(lyricsTrackId(kTrackA) == "0000000000000000000001" && lyricsTrackId("spotify:episode:0000000000000000000001").empty()
            && lyricsTrackId("spotify:track:short").empty() && lyricsTrackId("spotify:track:000000000000000000000/").empty(),
        "only a track uri has an id to ask with");
}

void testEvents()
{
    Lyrics lyrics;
    parseLyrics(answer("LINE_SYNCED", { line("\"500\"", "Say \"hi\""), line("\"1500\"", "Back\\slash") }), lyrics);
    JsonValue event;
    check(parseJson(lyricsEventJSON(kTrackA, lyrics), event) && event["trackId"].string() == kTrackA && event["sync"].string() == "line"
            && event["synced"].boolean() && event["provider"].string() == "Invented Lyrics Ltd" && event["lines"].items().size() == 2
            && event["lines"].items()[0]["t"].integer() == 500 && event["lines"].items()[0]["text"].string() == "Say \"hi\""
            && event["lines"].items()[1]["text"].string() == "Back\\slash",
        "the lyrics event is JSON with its times and text");
    parseLyrics(answer("UNSYNCED", { line("\"0\"", "a") }), lyrics);
    check(parseJson(lyricsEventJSON(kTrackA, lyrics), event) && event["sync"].string() == "unsynced" && !event["synced"].boolean(),
        "an unsynced event says so");
    check(parseJson(lyricsStateJSON(kTrackA, "loading"), event) && event["trackId"].string() == kTrackA && event["state"].string() == "loading",
        "the lyricsState event");
}

void testFuzz()
{
    std::string seed = answer("LINE_SYNCED", { line("\"500\"", "First line"), line("\"3200\"", "Second \xe2\x99\xaa line"), line("", "x") });
    std::mt19937 random(4321);
    int rounds = 4000;
    for (int round = 0; round < rounds; ++round) {
        std::string data = seed;
        int mutations = 1 + static_cast<int>(random() % 8);
        for (int m = 0; m < mutations && !data.empty(); ++m) {
            size_t at = random() % data.size();
            switch (random() % 4) {
            case 0: data[at] = static_cast<char>(random()); break;
            case 1: data.resize(at); break;
            case 2: data.insert(at, 1, "{}[]\",:0\\"[random() % 10]); break;
            default: data[at] ^= static_cast<char>(1 << (random() % 8)); break;
            }
        }
        Lyrics lyrics;
        if (parseLyrics(data, lyrics)) {
            JsonValue event;
            if (!parseJson(lyricsEventJSON(kTrackA, lyrics), event) || lyrics.lines.size() > kLyricsMaxLines) {
                check(false, "a fuzzed answer gives a JSON event within the caps");
                return;
            }
        }
    }
    check(true, ("fuzzed the lyrics answer for " + std::to_string(rounds) + " rounds").c_str());
}

// spclient's color-lyrics, answering each track's path from a table. Like the service, a request it
// won't take gets a 400 with no body: an id that isn't 22 base62 characters, any other query, or no
// App-Platform header. plainRefused makes it take only the image form.
class FakeLyricsHttp : public HttpClient {
public:
    std::map<std::string, std::pair<int, std::string>> answers;
    std::vector<HttpClientRequest> requests;
    bool plainRefused { false };

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        response = HttpClientResponse();
        if (request.url.rfind("https://apresolve.spotify.com/", 0) == 0) {
            response.status = 200;
            response.body = "{\"dealer\":[\"dealer.test:443\"],\"spclient\":[\"spclient.test:443\"]}";
            return true;
        }
        requests.push_back(request);
        const std::string prefix = "https://spclient.test:443/color-lyrics/v2/track/";
        if (request.url.rfind(prefix, 0) != 0) {
            response.error = "no such host";
            return false;
        }
        std::string rest = request.url.substr(prefix.size());
        size_t query = rest.find('?');
        std::string id = rest.substr(0, std::min<size_t>(22, query));
        std::string tail = query == std::string::npos ? std::string() : rest.substr(22, query - 22);
        bool platform = false;
        for (auto& h : request.headers)
            platform = platform || (h.first == "App-Platform" && h.second == "WebPlayer");
        bool idOk = id.size() == 22 && std::all_of(id.begin(), id.end(), [](char c) { return isalnum(static_cast<unsigned char>(c)) != 0; });
        bool image = tail.rfind("/image/https%3A%2F%2Fi.scdn.co%2Fimage%2F", 0) == 0;
        if (query == std::string::npos || rest.substr(query) != "?format=json&vocalRemoval=false&market=from_token" || !idOk || !platform
            || (!tail.empty() && !image) || (plainRefused && !image)) {
            response.status = 400;
            return true;
        }
        auto found = answers.find(id);
        if (found == answers.end()) {
            response.status = 404;
            return true;
        }
        if (found->second.first == 0) {
            response.error = "timed out";
            return false;
        }
        response.status = found->second.first;
        response.body = found->second.second;
        return true;
    }
};

std::string trackUri(int n)
{
    std::string digits = std::to_string(n);
    return "spotify:track:" + std::string(22 - digits.size(), '0') + digits;
}

struct Rig {
    FakeLyricsHttp http;
    FakeClock clock;
    ServiceResolver resolver { http };
    Spclient spclient { http, resolver, [](std::string& token, bool) {
                           token = "test-token-not-real";
                           return TokenProvider::Result::Ok;
                       } };
    std::vector<std::string> logs;
    LyricsSource source { spclient, clock, [this](const std::string& line) { logs.push_back(line); } };

    void set(int n, int status, const std::string& body) { http.answers[trackUri(n).substr(14)] = { status, body }; }
};

void testSource()
{
    Rig rig;
    rig.set(1, 200, answer("LINE_SYNCED", { line("\"1000\"", "Hello there") }));
    rig.set(2, 200, answer("UNSYNCED", { line("\"0\"", "Plain") }));
    rig.set(3, 403, "");
    rig.set(5, 500, "");
    rig.set(6, 0, "");
    rig.set(7, 200, "not json");
    rig.set(8, 200, answer("LINE_SYNCED", { line("\"0\"", "\xe2\x99\xaa") }));
    rig.set(9, 200, std::string(kLyricsMaxBody + 10, ' '));
    rig.set(10, 204, "");

    auto a = rig.source.fetch(trackUri(1));
    auto& req = rig.http.requests.back();
    bool bearer = false, accept = false;
    for (auto& h : req.headers) {
        bearer = bearer || (h.first == "Authorization" && h.second.rfind("Bearer ", 0) == 0);
        accept = accept || (h.first == "Accept" && h.second == "application/json");
    }
    check(a.outcome == LyricsSource::Outcome::Found && a.lyrics.sync == LyricsSync::Line && a.status == 200 && !a.cached,
        "a line-synced answer is found");
    check(req.method == "GET" && req.url == "https://spclient.test:443/color-lyrics/v2/track/0000000000000000000001?format=json&vocalRemoval=false&market=from_token"
            && bearer && accept,
        "it asks color-lyrics for the track's id with the bearer and JSON", req.url);
    check(rig.source.fetch(trackUri(2)).lyrics.sync == LyricsSync::Unsynced, "an unsynced answer is found as unsynced");
    check(rig.source.fetch(trackUri(3)).outcome == LyricsSource::Outcome::None, "a 403 is none");
    check(rig.source.fetch(trackUri(4)).outcome == LyricsSource::Outcome::None, "a 404 is none");
    check(rig.source.fetch(trackUri(10)).outcome == LyricsSource::Outcome::None, "a 204 is none");
    check(rig.source.fetch(trackUri(8)).outcome == LyricsSource::Outcome::None, "an instrumental is none");
    size_t before = rig.http.requests.size();
    auto again = rig.source.fetch(trackUri(4));
    check(again.cached && again.outcome == LyricsSource::Outcome::None && rig.http.requests.size() == before, "a none stays in memory and isn't asked again");
    check(rig.source.fetch(trackUri(5)).outcome == LyricsSource::Outcome::Error, "a 500 is an error");
    check(rig.source.fetch(trackUri(6)).outcome == LyricsSource::Outcome::Error, "no answer is an error");
    check(rig.source.fetch(trackUri(7)).outcome == LyricsSource::Outcome::Error, "text that isn't an answer is an error");
    check(rig.source.fetch(trackUri(9)).outcome == LyricsSource::Outcome::Error, "an answer over the limit is an error");
    before = rig.http.requests.size();
    rig.source.fetch(trackUri(5));
    check(rig.http.requests.size() == before + 1, "an error isn't kept, so the next ask goes out again");
    before = rig.http.requests.size();
    check(rig.source.fetch("spotify:episode:0000000000000000000001").outcome == LyricsSource::Outcome::None && rig.http.requests.size() == before,
        "an episode is none without a request");
    check(rig.source.cachedTracks() <= kLyricsCacheTracks, "the cache holds at most its track count", std::to_string(rig.source.cachedTracks()));
    bool quiet = true;
    for (auto& logLine : rig.logs)
        quiet = quiet && logLine.find("Hello") == std::string::npos && logLine.find("0000000000000000000001") == std::string::npos
            && logLine.find("test-token") == std::string::npos;
    check(quiet, "the log has no text, track or token");
}

void testRequestShape()
{
    check(lyricsPath("4uLU6hMCjMI75M1A2tKUQC") == "/color-lyrics/v2/track/4uLU6hMCjMI75M1A2tKUQC?format=json&vocalRemoval=false&market=from_token",
        "the plain path is the base62 id and the web player's query");
    check(lyricsPath("4uLU6hMCjMI75M1A2tKUQC", "https://i.scdn.co/image/ab67616d0000b273aa")
            == "/color-lyrics/v2/track/4uLU6hMCjMI75M1A2tKUQC/image/https%3A%2F%2Fi.scdn.co%2Fimage%2Fab67616d0000b273aa?format=json&vocalRemoval=false&market=from_token",
        "the image path carries the escaped cover url");
    check(lyricsPath("4uLU6hMCjMI75M1A2tKUQC", "https://example.com/x.jpg") == lyricsPath("4uLU6hMCjMI75M1A2tKUQC"),
        "a cover from anywhere else gets the plain form");
    check(lyricsTrackId("spotify:track:4uLU6hMCjMI75M1A2tKUQC") == "4uLU6hMCjMI75M1A2tKUQC" && lyricsTrackId("spotify:track:00112233445566778899aabbccddeeff").empty(),
        "the id is the uri's base62 id, never a hex gid");

    Rig rig;
    rig.set(1, 200, answer("LINE_SYNCED", { line("\"1000\"", "Hello there") }));
    auto a = rig.source.fetch(trackUri(1), "https://i.scdn.co/image/ab67616d0000b273aa");
    bool platform = false;
    for (auto& h : rig.http.requests.back().headers)
        platform = platform || (h.first == "App-Platform" && h.second == "WebPlayer");
    check(a.outcome == LyricsSource::Outcome::Found && rig.http.requests.size() == 1 && platform, "the plain form with App-Platform WebPlayer is found in one request");

    Rig picky;
    picky.http.plainRefused = true;
    picky.set(1, 200, answer("LINE_SYNCED", { line("\"1000\"", "Hello there") }));
    picky.set(2, 404, "");
    auto b = picky.source.fetch(trackUri(1), "https://i.scdn.co/image/ab67616d0000b273aa");
    check(b.outcome == LyricsSource::Outcome::Found && picky.http.requests.size() == 2 && picky.http.requests[1].url.find("/image/https%3A") != std::string::npos,
        "a 400 on the plain form tries the image form");
    size_t before = picky.http.requests.size();
    check(picky.source.fetch(trackUri(2), "https://i.scdn.co/image/bb").outcome == LyricsSource::Outcome::None && picky.http.requests.size() == before + 1,
        "the form that answered goes first next time");
    before = picky.http.requests.size();
    auto c = picky.source.fetch(trackUri(3));
    check(c.outcome == LyricsSource::Outcome::Refused && c.status == 400 && picky.http.requests.size() == before + 1,
        "a 400 with no cover to try is refused, not none and not an error");
    auto d = picky.source.fetch(trackUri(3));
    check(!d.cached && picky.http.requests.size() == before + 2, "a refusal isn't kept");
    bool named = false;
    for (auto& l : picky.logs)
        named = named || l.find("lyrics: refused, plain form, status 400") != std::string::npos;
    check(named, "the log names the refusal, its form and status");
}

void testCacheBudget()
{
    Rig rig;
    for (int n = 1; n <= 6; ++n)
        rig.set(n, 200, answer("LINE_SYNCED", { line("\"1000\"", "Track " + std::to_string(n)) }));
    for (int n = 1; n <= 6; ++n)
        rig.source.fetch(trackUri(n));
    check(rig.source.cachedTracks() == kLyricsCacheTracks, "the cache keeps the last tracks only", std::to_string(rig.source.cachedTracks()));
    size_t before = rig.http.requests.size();
    rig.source.fetch(trackUri(6));
    rig.source.fetch(trackUri(3));
    check(rig.http.requests.size() == before, "the last four come from memory");
    rig.source.fetch(trackUri(1));
    check(rig.http.requests.size() == before + 1, "an older one is asked for again");

    // Long lyrics: the byte budget bounds the cache below the track count.
    Rig big;
    std::vector<std::string> lines;
    for (size_t i = 0; i < 300; ++i)
        lines.push_back(line("\"" + std::to_string(i * 1000) + "\"", std::string(60, 'x')));
    std::string body = answer("LINE_SYNCED", lines);
    for (int n = 1; n <= 4; ++n)
        big.set(n, 200, body);
    for (int n = 1; n <= 4; ++n)
        big.source.fetch(trackUri(n));
    check(big.source.cachedBytes() <= kLyricsCacheBytes && big.source.cachedTracks() < 4, "the byte budget holds",
        std::to_string(big.source.cachedBytes()) + " bytes in " + std::to_string(big.source.cachedTracks()));
    Rig huge;
    lines.clear();
    for (size_t i = 0; i < kLyricsMaxLines; ++i)
        lines.push_back(line("\"" + std::to_string(i * 1000) + "\"", std::string(120, 'y')));
    huge.set(1, 200, answer("LINE_SYNCED", lines));
    check(huge.source.fetch(trackUri(1)).outcome == LyricsSource::Outcome::Found && huge.source.cachedTracks() == 0,
        "lyrics bigger than the whole budget are shown but not kept");
}

} // namespace

int main()
{
    testSyncTypes();
    testRefusals();
    testBounds();
    testEvents();
    testFuzz();
    testSource();
    testRequestShape();
    testCacheBudget();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
