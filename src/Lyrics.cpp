#include "Lyrics.h"

#include "Json.h"

#include <algorithm>
#include <cctype>

namespace App {

namespace {

bool isBase62(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// Cut to at most max bytes without splitting a UTF-8 character.
std::string cutUtf8(const std::string& text, size_t max)
{
    if (text.size() <= max)
        return text;
    size_t end = max;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80)
        --end;
    return text.substr(0, end);
}

// Whether the line has anything to sing: a character that isn't a space or a music note (U+266A,
// which marks an instrumental break).
bool hasWords(const std::string& words)
{
    for (size_t i = 0; i < words.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(words[i]);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            continue;
        if (c == 0xe2 && i + 2 < words.size() && static_cast<unsigned char>(words[i + 1]) == 0x99
            && static_cast<unsigned char>(words[i + 2]) == 0xaa) {
            i += 2;
            continue;
        }
        return true;
    }
    return false;
}

} // namespace

size_t Lyrics::bytes() const
{
    size_t total = sizeof(Lyrics) + provider.size() + language.size();
    for (auto& line : lines)
        total += sizeof(LyricsLine) + line.words.size();
    return total;
}

bool parseLyrics(const std::string& json, Lyrics& out)
{
    out = Lyrics();
    JsonLimits limits;
    limits.maxBytes = kLyricsMaxBody;
    limits.maxValues = kLyricsMaxLines * 8 + 64;
    JsonValue root;
    if (!parseJson(json, root, limits) || !root.isObject())
        return false;
    const JsonValue& lyrics = root["lyrics"];
    if (!lyrics.isObject())
        return false;
    const std::string& syncType = lyrics["syncType"].string();
    bool anyWords = false;
    bool allTimed = true;
    for (auto& item : lyrics["lines"].items()) {
        if (out.lines.size() >= kLyricsMaxLines)
            break;
        if (!item.isObject())
            continue;
        LyricsLine line;
        line.words = cutUtf8(item["words"].string(), kLyricsMaxLineBytes);
        int64_t start = item["startTimeMs"].integer(-1);
        if (start < 0 || start > kLyricsMaxTimeMs)
            allTimed = false;
        line.startMs = std::max<int64_t>(0, std::min(start, kLyricsMaxTimeMs));
        anyWords = anyWords || hasWords(line.words);
        out.lines.push_back(std::move(line));
    }
    const std::string& display = lyrics["providerDisplayName"].string();
    out.provider = cutUtf8(display.empty() ? lyrics["provider"].string() : display, kLyricsMaxProviderBytes);
    out.language = cutUtf8(lyrics["language"].string(), 16);
    out.rtl = lyrics["isRtlLanguage"].boolean();
    if (!anyWords) {
        out.lines.clear();
        out.sync = LyricsSync::None;
        return true;
    }
    // LINE_SYNCED, and any later kind with a time on each line, follows the clock. UNSYNCED, or
    // lines missing a time, read as plain text.
    if (syncType != "UNSYNCED" && allTimed) {
        out.sync = LyricsSync::Line;
        std::stable_sort(out.lines.begin(), out.lines.end(), [](const LyricsLine& a, const LyricsLine& b) { return a.startMs < b.startMs; });
    } else {
        out.sync = LyricsSync::Unsynced;
        for (auto& line : out.lines)
            line.startMs = 0;
    }
    return true;
}

const char* lyricsSyncName(LyricsSync sync)
{
    switch (sync) {
    case LyricsSync::Line: return "line";
    case LyricsSync::Unsynced: return "unsynced";
    case LyricsSync::None: break;
    }
    return "none";
}

std::string lyricsTrackId(const std::string& uri)
{
    static const std::string prefix = "spotify:track:";
    if (uri.size() != prefix.size() + 22 || uri.compare(0, prefix.size(), prefix) != 0)
        return { };
    std::string id = uri.substr(prefix.size());
    for (char c : id) {
        if (!isBase62(c))
            return { };
    }
    return id;
}

std::string lyricsPath(const std::string& id, const std::string& coverUrl)
{
    static const std::string coverPrefix = "https://i.scdn.co/image/";
    std::string path = "/color-lyrics/v2/track/" + id;
    if (coverUrl.size() > coverPrefix.size() && coverUrl.compare(0, coverPrefix.size(), coverPrefix) == 0) {
        static const char hex[] = "0123456789ABCDEF";
        path += "/image/";
        for (unsigned char c : coverUrl) {
            if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
                path += static_cast<char>(c);
            else {
                path += '%';
                path += hex[c >> 4];
                path += hex[c & 15];
            }
        }
    }
    return path + kLyricsQuery;
}

std::string lyricsEventJSON(const std::string& trackUri, const Lyrics& lyrics)
{
    std::string out = "{\"trackId\":";
    jsonAppendString(out, trackUri);
    out += ",\"sync\":";
    jsonAppendString(out, lyricsSyncName(lyrics.sync));
    out += ",\"synced\":";
    out += lyrics.sync == LyricsSync::Line ? "true" : "false";
    out += ",\"provider\":";
    jsonAppendString(out, lyrics.provider);
    out += ",\"language\":";
    jsonAppendString(out, lyrics.language);
    out += ",\"rtl\":";
    out += lyrics.rtl ? "true" : "false";
    out += ",\"lines\":[";
    for (size_t i = 0; i < lyrics.lines.size(); ++i) {
        if (i)
            out += ',';
        out += "{\"t\":" + std::to_string(lyrics.lines[i].startMs) + ",\"text\":";
        jsonAppendString(out, lyrics.lines[i].words);
        out += '}';
    }
    out += "]}";
    return out;
}

std::string lyricsStateJSON(const std::string& trackUri, const char* state)
{
    std::string out = "{\"trackId\":";
    jsonAppendString(out, trackUri);
    out += ",\"state\":";
    jsonAppendString(out, state);
    out += '}';
    return out;
}

const char* lyricsOutcomeName(LyricsSource::Outcome outcome)
{
    switch (outcome) {
    case LyricsSource::Outcome::Found: return "found";
    case LyricsSource::Outcome::None: return "none";
    case LyricsSource::Outcome::Refused: return "refused";
    case LyricsSource::Outcome::Error: break;
    }
    return "error";
}

LyricsSource::LyricsSource(Spclient& spclient, Clock& clock, std::function<void(const std::string&)> log)
    : m_spclient(spclient)
    , m_clock(clock)
    , m_log(std::move(log))
{
}

size_t LyricsSource::cachedBytes() const
{
    size_t total = 0;
    for (auto& entry : m_cache)
        total += entry.uri.size() + entry.result.lyrics.bytes();
    return total;
}

LyricsSource::Result LyricsSource::fetch(const std::string& trackUri, const std::string& coverUrl)
{
    for (auto it = m_cache.begin(); it != m_cache.end(); ++it) {
        if (it->uri != trackUri)
            continue;
        m_cache.splice(m_cache.begin(), m_cache, it);
        Result result = m_cache.front().result;
        result.cached = true;
        result.status = 0;
        log(std::string("lyrics: ") + lyricsOutcomeName(result.outcome) + " from memory, " + std::to_string(result.lyrics.lines.size()) + " lines, "
            + lyricsSyncName(result.lyrics.sync));
        return result;
    }
    Result result;
    std::string id = lyricsTrackId(trackUri);
    if (id.empty()) {
        result.outcome = Outcome::None;
        log("lyrics: none, the item isn't a track");
        return result;
    }
    uint64_t started = m_clock.monotonicMs();
    // The image form needs the cover, so without one there's only the plain form.
    bool canImage = lyricsPath(id, coverUrl) != lyricsPath(id);
    bool image = m_imageFirst && canImage;
    SpclientResult answer;
    for (int tries = 0; tries < 2; ++tries) {
        ++m_requests;
        answer = m_spclient.request("GET", lyricsPath(id, image ? coverUrl : std::string()), { }, { },
            { { "Accept", "application/json" }, { "App-Platform", kLyricsPlatform } });
        if (answer.status != 400 || !canImage)
            break;
        log(std::string("lyrics: the ") + (image ? "image" : "plain") + " form got a 400, trying the " + (image ? "plain" : "image") + " one");
        image = !image;
    }
    if (answer.status != 0 && answer.status != 400)
        m_imageFirst = image;
    result.status = answer.status;
    const char* form = image ? "image form" : "plain form";
    std::string ms = std::to_string(m_clock.monotonicMs() - started);
    if (answer.ok() && answer.body.size() > kLyricsMaxBody) {
        result.outcome = Outcome::Error;
        log("lyrics: error, the answer is over " + std::to_string(kLyricsMaxBody / 1024) + " KiB, " + ms + " ms");
        return result;
    }
    if (answer.status == 204 || answer.status == 403 || answer.status == 404 || (answer.ok() && answer.body.empty()))
        result.outcome = Outcome::None;
    else if (answer.status == 400)
        result.outcome = Outcome::Refused;
    else if (answer.ok() && parseLyrics(answer.body, result.lyrics))
        result.outcome = result.lyrics.sync == LyricsSync::None ? Outcome::None : Outcome::Found;
    else
        result.outcome = Outcome::Error;
    log(std::string("lyrics: ") + lyricsOutcomeName(result.outcome) + ", " + form + ", status " + std::to_string(answer.status) + ", "
        + std::to_string(result.lyrics.lines.size()) + " lines, " + lyricsSyncName(result.lyrics.sync) + ", " + ms + " ms"
        + (answer.tokenRefused || answer.tokenUnavailable ? ", no token" : ""));
    if (result.outcome == Outcome::Found || result.outcome == Outcome::None)
        remember(trackUri, result);
    return result;
}

void LyricsSource::remember(const std::string& uri, const Result& result)
{
    if (uri.size() + result.lyrics.bytes() > kLyricsCacheBytes)
        return;
    m_cache.push_front({ uri, result });
    while (m_cache.size() > kLyricsCacheTracks || cachedBytes() > kLyricsCacheBytes)
        m_cache.pop_back();
}

void LyricsSource::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

} // namespace App
