// The player against a fake spclient, a fake CDN and a fake access point: the track and its file,
// the audio key and every way it can be refused, storage-resolve, ranges with failures and
// failover, AES-128-CTR, Ogg Vorbis from tone.ogg, seeks, gapless, pause, HOME, and the memory it
// holds over half an hour. Nothing here touches a network.

#include "Aes.h"
#include "AudioDecrypt.h"
#include "AudioKey.h"
#include "AudioPlayer.h"
#include "AudioTrace.h"
#include "ConnectProto.h"
#include "Executor.h"
#include "Login5.h"
#include "OggPages.h"
#include "Protobuf.h"
#include "Spclient.h"
#include "TrackFiles.h"
#include "VorbisStream.h"
#include "check.h"
#include "fake/FakeAudioSink.h"
#include "fake/FakeClock.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <thread>

using namespace App;

namespace {

std::vector<uint8_t> readFile(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::vector<uint8_t> fromHex(const char* hex)
{
    std::vector<uint8_t> out;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2)
        out.push_back(static_cast<uint8_t>(strtoul(std::string(hex + i, 2).c_str(), nullptr, 16)));
    return out;
}

std::string trackUri(int n)
{
    static const char* digits = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    std::string id(22, '0');
    for (int i = 21; i >= 0 && n; --i, n /= 62)
        id[static_cast<size_t>(i)] = digits[n % 62];
    return "spotify:track:" + id;
}

void putFloat(std::vector<uint8_t>& out, size_t at, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    for (int i = 0; i < 4; ++i)
        out[at + static_cast<size_t>(i)] = static_cast<uint8_t>(bits >> (8 * i));
}

void putLe32(uint8_t* at, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        at[i] = static_cast<uint8_t>(value >> (8 * i));
}

// tone.ogg with its audio pages played copies times over, granules, sequence numbers and CRCs
// redone, so it reads as one long stream.
std::vector<uint8_t> repeatOgg(const std::vector<uint8_t>& ogg, int copies)
{
    std::vector<std::pair<size_t, OggPageInfo>> pages;
    size_t at = 0;
    while (at < ogg.size()) {
        OggPageInfo page;
        if (readOggPage(ogg.data() + at, ogg.size() - at, page) != OggResult::Page)
            break;
        pages.push_back({ at, page });
        at += page.size;
    }
    size_t firstAudio = 0;
    while (firstAudio < pages.size() && pages[firstAudio].second.granule <= 0)
        ++firstAudio;
    int64_t span = pages.back().second.granule;
    std::vector<uint8_t> out(ogg.begin(), ogg.begin() + static_cast<long>(pages[firstAudio].first));
    uint32_t sequence = pages[firstAudio].second.sequence;
    for (int copy = 0; copy < copies; ++copy) {
        for (size_t i = firstAudio; i < pages.size(); ++i) {
            size_t start = out.size();
            out.insert(out.end(), ogg.begin() + static_cast<long>(pages[i].first),
                ogg.begin() + static_cast<long>(pages[i].first + pages[i].second.size));
            uint8_t* page = out.data() + start;
            bool last = copy == copies - 1 && i == pages.size() - 1;
            page[5] = static_cast<uint8_t>(last ? (page[5] | 0x04) : (page[5] & ~0x04));
            uint64_t granule = static_cast<uint64_t>(pages[i].second.granule + span * copy);
            for (int b = 0; b < 8; ++b)
                page[6 + b] = static_cast<uint8_t>(granule >> (8 * b));
            putLe32(page + 18, sequence++);
            putLe32(page + 22, 0);
            putLe32(page + 22, oggCrc(page, pages[i].second.size));
        }
    }
    return out;
}

// The file as the CDN keeps it: a 167-byte head with the gain at 144, the Ogg stream, the whole
// thing encrypted with the key.
std::vector<uint8_t> spotifyFile(const std::vector<uint8_t>& ogg, const uint8_t key[16], float gainDb, float peak)
{
    std::vector<uint8_t> file(kSpotifyHeaderBytes, 0);
    memcpy(file.data(), "OggS", 4);
    putFloat(file, kNormalizationOffset, gainDb);
    putFloat(file, kNormalizationOffset + 4, peak);
    putFloat(file, kNormalizationOffset + 8, gainDb);
    putFloat(file, kNormalizationOffset + 12, peak);
    file.insert(file.end(), ogg.begin(), ogg.end());
    AudioDecrypt crypt(key);
    crypt.apply(0, file.data(), file.size());
    return file;
}

// What VorbisStream makes of the whole stream at once, the reference every test compares with.
std::vector<int16_t> referenceDecode(const std::vector<uint8_t>& ogg, float gain = 1)
{
    VorbisStream vorbis;
    vorbis.setGain(gain);
    std::vector<int16_t> out;
    size_t at = 0;
    while (at < ogg.size()) {
        size_t used = 0;
        size_t chunk = std::min<size_t>(ogg.size() - at, 8192);
        auto status = vorbis.decode(ogg.data() + at, chunk, used);
        if (status == VorbisStream::Status::Failed)
            break;
        if (status == VorbisStream::Status::NeedMore) {
            if (chunk == ogg.size() - at)
                break;
            // Too little for one packet: hand it more by giving the rest.
            status = vorbis.decode(ogg.data() + at, ogg.size() - at, used);
            if (status != VorbisStream::Status::Took)
                break;
        }
        at += used;
        out.insert(out.end(), vorbis.pcm(), vorbis.pcm() + vorbis.frames() * 2);
    }
    return out;
}

struct FakeTrack {
    std::string uri;
    int64_t durationMs { 0 };
    std::vector<uint8_t> fileId;
    uint32_t format { kFormatOggVorbis160 };
    std::string forbidden;
    bool noFile { false };
};

// apresolve, extended-metadata and storage-resolve.
class FakeService : public HttpClient {
public:
    std::map<std::string, FakeTrack> tracks;
    // storage-resolve's answer: urls per file id hex, the result kind, and how often v2 fails.
    std::map<std::string, std::vector<std::string>> urls;
    int storageKind { 0 };
    int v2Status { 200 };
    int storageCalls { 0 };
    int metadataCalls { 0 };
    std::vector<std::string> paths;

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        response = HttpClientResponse();
        if (request.url.rfind("https://apresolve.spotify.com/", 0) == 0) {
            response.status = 200;
            response.body = "{\"dealer\":[\"dealer.test:443\"],\"spclient\":[\"spclient.test:443\"]}";
            return true;
        }
        std::string prefix = "https://spclient.test:443";
        if (request.url.rfind(prefix, 0) != 0)
            return false;
        std::string path = request.url.substr(prefix.size());
        paths.push_back(path);
        if (path == "/extended-metadata/v0/extended-metadata") {
            ++metadataCalls;
            response.status = 200;
            response.body = metadata(request.body);
            return true;
        }
        std::string v2 = "/storage-resolve/v2/files/audio/interactive/";
        std::string v1 = "/storage-resolve/files/audio/interactive/";
        if (path.rfind(v2, 0) == 0 || path.rfind(v1, 0) == 0) {
            ++storageCalls;
            bool isV2 = path.rfind(v2, 0) == 0;
            if (isV2 && v2Status != 200) {
                response.status = v2Status;
                return true;
            }
            std::string hex = path.substr(path.rfind('/') + 1);
            ProtoWriter answer;
            answer.varint(1, static_cast<uint64_t>(storageKind));
            for (auto& url : urls[hex])
                answer.string(2, url);
            answer.bytes(4, fromHex(hex.c_str()));
            response.status = 200;
            response.body.assign(answer.data().begin(), answer.data().end());
            return true;
        }
        response.status = 404;
        return true;
    }

private:
    std::string metadata(const std::string& body)
    {
        ProtoWriter array;
        bool episodes = body.find("spotify:episode:") != std::string::npos;
        array.varint(2, episodes ? kExtensionEpisodeV4Kind : kExtensionTrackV4);
        ProtoReader reader(reinterpret_cast<const uint8_t*>(body.data()), body.size());
        ProtoField field;
        while (reader.next(field)) {
            ProtoField uri;
            if (field.number != 2 || !protoFindBytes(field.data, field.size, 1, uri))
                continue;
            std::string text = protoText(uri);
            auto found = tracks.find(text);
            ProtoWriter header;
            header.varint(1, found == tracks.end() ? 404 : 200);
            ProtoWriter entry;
            entry.message(1, header);
            entry.string(2, text);
            if (found != tracks.end()) {
                const FakeTrack& t = found->second;
                uint8_t gid[16];
                gidFromUri(t.uri, gid);
                ProtoWriter track;
                track.bytes(1, gid, 16);
                track.varint(7, static_cast<uint64_t>(t.durationMs) * 2);
                if (!t.forbidden.empty()) {
                    ProtoWriter restriction;
                    restriction.string(5, "premium");
                    restriction.string(3, t.forbidden);
                    track.message(episodes ? 75 : 11, restriction);
                }
                if (!t.noFile) {
                    ProtoWriter file;
                    file.bytes(1, t.fileId);
                    file.varint(2, t.format);
                    track.message(12, file);
                }
                ProtoWriter any;
                any.string(1, episodes ? "type.googleapis.com/spotify.metadata.Episode" : "type.googleapis.com/spotify.metadata.Track");
                any.message(2, track);
                entry.message(3, any);
            }
            array.message(3, entry);
        }
        ProtoWriter out;
        out.message(2, array);
        return std::string(out.data().begin(), out.data().end());
    }
};

// Range GETs over the files it holds, with failures to order.
class FakeCdn : public HttpClient {
public:
    std::map<std::string, std::vector<uint8_t>> files;
    // Statuses the next requests get instead of the bytes, in order.
    std::deque<int> failures;
    // A url that always answers with this status.
    std::map<std::string, int> broken;
    bool badRange { false };
    bool fullFile { false };
    int requests { 0 };
    uint64_t bytesServed { 0 };
    size_t largest { 0 };

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        response = HttpClientResponse();
        ++requests;
        if (!failures.empty()) {
            response.status = failures.front();
            failures.pop_front();
            return response.status != 0;
        }
        auto down = broken.find(request.url);
        if (down != broken.end()) {
            response.status = down->second;
            return true;
        }
        auto found = files.find(request.url);
        if (found == files.end()) {
            response.status = 404;
            return true;
        }
        const auto& file = found->second;
        if (!request.rangeLast || request.rangeFirst >= file.size() || fullFile) {
            response.status = 200;
            response.body.assign(file.begin(), file.end());
            return true;
        }
        uint64_t last = std::min<uint64_t>(request.rangeLast, file.size() - 1);
        response.status = 206;
        response.body.assign(file.begin() + static_cast<long>(request.rangeFirst), file.begin() + static_cast<long>(last + 1));
        uint64_t claimed = badRange ? request.rangeFirst + 1 : request.rangeFirst;
        response.headers.emplace_back("Content-Range",
            "bytes " + std::to_string(claimed) + "-" + std::to_string(last) + "/" + std::to_string(file.size()));
        bytesServed += response.body.size();
        largest = std::max(largest, response.body.size());
        return true;
    }
};

// The access point's side of the key: answers what it's told to, a turn after the request.
struct FakeKeys {
    enum class Mode { Give, Refuse, Silent, Truncated, TransientThenGive };
    std::map<std::string, std::vector<uint8_t>> keys;
    std::map<std::string, Mode> modes;
    std::map<std::string, uint16_t> codes;
    std::map<std::string, int> asked;
    std::deque<std::pair<uint8_t, std::vector<uint8_t>>> outbox;
    int requests { 0 };

    bool send(uint8_t cmd, const std::vector<uint8_t>& payload)
    {
        if (cmd != kPacketRequestKey || payload.size() != 42)
            return false;
        ++requests;
        std::string file = hexString(payload.data(), 20);
        int n = ++asked[file];
        std::vector<uint8_t> sequence(payload.begin() + 36, payload.begin() + 40);
        Mode mode = modes.count(file) ? modes[file] : Mode::Give;
        if (mode == Mode::TransientThenGive)
            mode = n == 1 ? Mode::Refuse : Mode::Give;
        std::vector<uint8_t> answer = sequence;
        switch (mode) {
        case Mode::Give:
            answer.insert(answer.end(), keys[file].begin(), keys[file].end());
            outbox.push_back({ kPacketAesKey, answer });
            break;
        case Mode::Refuse: {
            uint16_t code = codes.count(file) ? codes[file] : kKeyErrorPersistent;
            if (modes[file] == Mode::TransientThenGive)
                code = kKeyErrorTransient;
            answer.push_back(static_cast<uint8_t>(code >> 8));
            answer.push_back(static_cast<uint8_t>(code));
            outbox.push_back({ kPacketAesKeyError, answer });
            break;
        }
        case Mode::Truncated:
            answer.insert(answer.end(), keys[file].begin(), keys[file].begin() + 10);
            outbox.push_back({ kPacketAesKey, answer });
            break;
        case Mode::Silent:
            break;
        default:
            break;
        }
        return true;
    }
};

struct Rig {
    FakeClock clock;
    FakeService service;
    FakeCdn cdn;
    FakeKeys keys;
    FakeAudioSink sink { 16384 };
    ServiceResolver resolver { service };
    Spclient spclient { service, resolver, [](std::string& token, bool) { token = "fake-token"; return TokenProvider::Result::Ok; } };
    std::vector<std::string> lines;
    AudioPlayer player;
    std::string country { "US" };
    int nextFile { 1 };

    explicit Rig(AudioPlayerOptions options = { })
        : player({ cdn, clock, sink }, options, [this](const std::string& line) {
            lines.push_back(line);
            if (getenv("PLAYER_TEST_LOG"))
                printf("     %s\n", line.c_str());
        })
    {
        PlayerLink link;
        link.spclient = &spclient;
        link.send = [this](uint8_t cmd, const std::vector<uint8_t>& payload) { return keys.send(cmd, payload); };
        link.country = [this] { return country; };
        link.catalogue = [] { return std::string("premium"); };
        player.link(link);
    }

    // A track whose file is ogg, with its key and two CDN urls.
    std::string add(int n, const std::vector<uint8_t>& ogg, int64_t durationMs, float gainDb = 0, float peak = 1, bool episode = false)
    {
        FakeTrack track;
        track.uri = trackUri(n);
        if (episode)
            track.uri = "spotify:episode:" + track.uri.substr(14);
        track.durationMs = durationMs;
        track.fileId.assign(20, 0);
        track.fileId[0] = static_cast<uint8_t>(nextFile >> 8);
        track.fileId[19] = static_cast<uint8_t>(nextFile++);
        std::string hex = hexString(track.fileId.data(), 20);
        std::vector<uint8_t> key(16);
        for (size_t i = 0; i < 16; ++i)
            key[i] = static_cast<uint8_t>(rand());
        keys.keys[hex] = key;
        std::string a = "https://cdn-a.test/audio/" + hex;
        std::string b = "https://cdn-b.test/audio/" + hex;
        cdn.files[a] = spotifyFile(ogg, key.data(), gainDb, peak);
        cdn.files[b] = cdn.files[a];
        service.urls[hex] = { a, b };
        service.tracks[track.uri] = track;
        return track.uri;
    }

    std::string fileHex(const std::string& uri) { return hexString(service.tracks[uri].fileId.data(), 20); }

    // One pass of every thread, then ms of the clock with the speakers taking as much.
    void pump(uint32_t ms = 10)
    {
        player.step();
        while (!keys.outbox.empty()) {
            auto packet = keys.outbox.front();
            keys.outbox.pop_front();
            player.packet(packet.first, packet.second);
        }
        for (int i = 0; i < 64 && player.decodeStep(); ++i) { }
        for (int i = 0; i < 4 && player.audioStep(); ++i) { }
        clock.advance(ms);
        sink.drain(static_cast<size_t>(44100) * ms / 1000);
    }

    // Pumps until done() or the clock went limitMs past now.
    template<typename Done>
    bool pumpUntil(Done done, uint64_t limitMs)
    {
        uint64_t until = clock.monotonicMs() + limitMs;
        while (clock.monotonicMs() < until) {
            if (done())
                return true;
            pump();
        }
        return done();
    }

    bool logged(const std::string& text) const
    {
        for (auto& line : lines) {
            if (line.find(text) != std::string::npos)
                return true;
        }
        return false;
    }
};

// Where the sink's samples from at match ref, searched within slack frames of near. -1 when nowhere.
long matchAt(const std::vector<int16_t>& got, size_t at, const std::vector<int16_t>& ref, size_t near, size_t slack, size_t frames)
{
    if (got.size() < (at + frames) * 2)
        return -1;
    size_t from = near > slack ? near - slack : 0;
    for (size_t r = from; r <= near + slack && (r + frames) * 2 <= ref.size(); ++r) {
        if (!memcmp(got.data() + at * 2, ref.data() + r * 2, frames * 4))
            return static_cast<long>(r);
    }
    return -1;
}

void testPieces(const std::vector<uint8_t>& tone)
{
    // AES-128 from SP 800-38A F.5.1: the keystream for the first block is plaintext ^ ciphertext.
    auto key = fromHex("2b7e151628aed2a6abf7158809cf4f3c");
    auto counter = fromHex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    auto plain = fromHex("6bc1bee22e409f96e93d7e117393172a");
    auto cipher = fromHex("874d6191b620e3261bef6864990db6ce");
    Aes aes(key.data(), 16);
    uint8_t block[16];
    aes.encryptBlock(counter.data(), block);
    bool same = true;
    for (int i = 0; i < 16; ++i)
        same = same && block[i] == (plain[static_cast<size_t>(i)] ^ cipher[static_cast<size_t>(i)]);
    check(same, "AES-128 matches SP 800-38A's CTR vector");

    uint8_t at[16];
    audioCounter(0, at);
    check(!memcmp(at, kAudioIv, 16), "the counter at 0 is the IV");
    audioCounter(16 * 0x6dull, at);
    check(at[15] == 0x00 && at[14] == 0x0e, "the counter carries into the next byte", hexString(at, 16));

    // Any offset decrypts alone the same as the whole file from 0.
    std::vector<uint8_t> data(5000);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<uint8_t>(i * 7);
    uint8_t audioKey[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    AudioDecrypt crypt(audioKey);
    auto whole = data;
    crypt.apply(0, whole.data(), whole.size());
    auto pieces = data;
    size_t cuts[] = { 0, 3, 17, 160, 161, 2049, 5000 };
    for (size_t i = 0; i + 1 < sizeof(cuts) / sizeof(cuts[0]); ++i)
        crypt.apply(cuts[i], pieces.data() + cuts[i], cuts[i + 1] - cuts[i]);
    check(whole == pieces, "AES-CTR from any offset matches from 0");
    crypt.apply(0, whole.data(), whole.size());
    check(whole == data, "AES-CTR twice gives the bytes back");

    // A track uri and its gid, both ways.
    uint8_t gid[16];
    std::string uri = "spotify:track:6rqhFgbbKwnb9MLmUQDhG6";
    check(gidFromUri(uri, gid) && trackUriFromGid(gid, 16) == uri, "a track uri to its gid and back");
    check(gidFromUri("spotify:episode:6rqhFgbbKwnb9MLmUQDhG6", gid) && trackUriFromGid(gid, 16) == uri, "an episode's gid is read the same way");
    check(!gidFromUri("spotify:artist:6rqhFgbbKwnb9MLmUQDhG6", gid), "an artist has no file");
    check(!gidFromUri("spotify:track:6rqhFgbbKwnb9MLmUQDhG", gid), "a short id isn't a track");
    check(!gidFromUri("spotify:track:zzzzzzzzzzzzzzzzzzzzzz", gid), "an id past 128 bits isn't a track");

    // The file the bitrate asks for, and what restrictions and dates do.
    PlayableTrack track;
    gidFromUri(uri, gid);
    track.gid.assign(gid, gid + 16);
    track.durationMs = 1000;
    AudioFileRef f96, f320;
    f96.format = kFormatOggVorbis96;
    f320.format = kFormatOggVorbis320;
    track.files = { f96, f320 };
    check(pickFile(track, 160) && pickFile(track, 160)->format == kFormatOggVorbis96, "160 falls back to 96 before 320");
    check(pickFile(track, 320) && pickFile(track, 320)->format == kFormatOggVorbis320, "320 takes 320");
    check(availability(track, "US", "premium", 1700000000, 160) == Availability::Playable, "a plain track plays");
    TrackRestriction forbidden;
    forbidden.catalogues = { "premium" };
    forbidden.countriesForbidden = "DEUS";
    forbidden.hasForbidden = true;
    track.restrictions = { forbidden };
    check(availability(track, "US", "premium", 1700000000, 160) == Availability::Blacklisted, "a forbidden country doesn't play");
    check(availability(track, "SE", "premium", 1700000000, 160) == Availability::Playable, "another country plays");
    std::string why;
    check(availability(track, "", "premium", 1700000000, 160, &why) == Availability::Playable && why.find("no country yet") != std::string::npos,
        "with no country the country rules are left out, and the reason says so", why);
    TrackRestriction allowed;
    allowed.catalogues = { "premium" };
    allowed.countriesAllowed = "SE";
    allowed.hasAllowed = true;
    track.restrictions = { allowed };
    why.clear();
    check(availability(track, "US", "premium", 1700000000, 160, &why) == Availability::NotWhitelisted
            && why.find("countries_allowed lists 1") != std::string::npos && why.find("US") == std::string::npos,
        "an allow list without the country doesn't play, and the reason names the field, not the country", why);
    TrackRestriction free;
    free.catalogues = { "free" };
    free.countriesAllowed = "SE";
    free.hasAllowed = true;
    track.restrictions = { free };
    check(availability(track, "US", "premium", 1700000000, 160) == Availability::Playable, "another catalogue's rule doesn't apply");
    track.restrictions.clear();
    track.earliestLive = 1800000000;
    why.clear();
    check(availability(track, "US", "premium", 1700000000, 160, &why) == Availability::Embargo
            && why.find("earliest_live_timestamp 2027-01-15 is after now 2023-11-14") != std::string::npos,
        "a track not out yet doesn't play, with both dates in the reason", why);
    track.earliestLive = 1100000000;
    check(availability(track, "US", "premium", 1700000000, 160) == Availability::Playable, "a track out since 2004 plays");
    // The console's clock read 2007 before the clock fix: dates aren't checked against a clock before 2020.
    track.earliestLive = 1600000000;
    why.clear();
    check(availability(track, "US", "premium", 1197590400, 160, &why) == Availability::Playable
            && why.find("release dates not checked, the clock says 2007") != std::string::npos,
        "a clock in 2007 doesn't hold back a 2020 track", why);
    track.availableFrom = { 1600000000 };
    check(availability(track, "US", "premium", 1197590400, 160) == Availability::Playable, "nor its availability start");
    check(availability(track, "US", "premium", 1500000000, 160) == Availability::Playable, "a clock past 2017 but before 2020 isn't trusted either");
    track.availableFrom = { 1800000000, 1900000000 };
    track.earliestLive = 0;
    check(availability(track, "US", "premium", 1700000000, 160) == Availability::Embargo, "availability starts all after now don't play");
    track.availableFrom.clear();
    track.earliestLive = 0;
    track.files.clear();
    check(availability(track, "US", "premium", 1700000000, 160) == Availability::NoOggFile, "no Ogg file, no play");

    // Ogg pages: tone.ogg reads, its CRCs hold, and a flipped byte is refused.
    OggPageInfo page;
    check(readOggPage(tone.data(), tone.size(), page) == OggResult::Page && (page.flags & 0x02), "tone.ogg starts with its first page");
    auto bad = tone;
    bad[40] ^= 1;
    check(readOggPage(bad.data(), bad.size(), page) == OggResult::Bad, "a page with a wrong CRC is refused");
    check(readOggPage(tone.data(), 20, page) == OggResult::NeedMore, "half a page header needs more");
    auto huge = tone;
    huge[26] = 255;
    check(readOggPage(huge.data(), huge.size(), page) != OggResult::Page, "a lacing table past the data isn't a page");

    // The gain: track gain, capped by the peak and by kMaxNormalizationGain.
    std::vector<uint8_t> head(kSpotifyHeaderBytes, 0);
    putFloat(head, kNormalizationOffset, -6.0f);
    putFloat(head, kNormalizationOffset + 4, 0.5f);
    Normalization n;
    check(readNormalization(head.data(), head.size(), n) && std::fabs(normalizationFactor(n) - 0.501f) < 0.01f, "-6 dB is about half");
    putFloat(head, kNormalizationOffset, 12.0f);
    putFloat(head, kNormalizationOffset + 4, 0.5f);
    check(readNormalization(head.data(), head.size(), n) && std::fabs(normalizationFactor(n) - 2.0f) < 0.01f, "+12 dB stops at 1/peak");
    putFloat(head, kNormalizationOffset, 30.0f);
    putFloat(head, kNormalizationOffset + 4, 0.01f);
    check(readNormalization(head.data(), head.size(), n) && normalizationFactor(n) <= kMaxNormalizationGain, "the gain never goes past the cap");
    putFloat(head, kNormalizationOffset, NAN);
    check(!readNormalization(head.data(), head.size(), n), "a gain that isn't a number is ignored");
}

void testKeyClient()
{
    FakeClock clock;
    std::vector<std::vector<uint8_t>> sent;
    AudioKeyClient keys(clock, [&](uint8_t cmd, const std::vector<uint8_t>& payload) {
        if (cmd == kPacketRequestKey)
            sent.push_back(payload);
        return true;
    });
    uint8_t file[20] = { 0xaa };
    uint8_t gid[16] = { 0xbb };
    auto request = encodeKeyRequest(file, gid, 0x01020304);
    check(request.size() == 42 && request[0] == 0xaa && request[20] == 0xbb && request[36] == 1 && request[39] == 4 && request[40] == 0
            && request[41] == 0,
        "the key request is file, gid, sequence and two zeros");

    // A 0x0002 tries again a second later, at most three times, then gives up.
    uint32_t handle = keys.request(file, gid);
    KeyResult result;
    for (int i = 0; i < 3; ++i) {
        keys.step();
        if (sent.size() <= static_cast<size_t>(i))
            break;
        std::vector<uint8_t> error(sent.back().begin() + 36, sent.back().begin() + 40);
        error.push_back(0);
        error.push_back(2);
        keys.packet(kPacketAesKeyError, error);
        clock.advance(kKeyRetryDelayMs);
        keys.step();
    }
    check(keys.result(handle, result) && result.outcome == KeyOutcome::Refused && result.code == 2 && result.attempts == 3,
        "a transient refusal tries three times, no more", std::to_string(result.attempts) + " tries");
    check(sent.size() == 3, "three requests went out", std::to_string(sent.size()));

    // A 0x0001 is final at once.
    sent.clear();
    handle = keys.request(file, gid);
    keys.step();
    std::vector<uint8_t> error(sent.back().begin() + 36, sent.back().begin() + 40);
    error.push_back(0);
    error.push_back(1);
    keys.packet(kPacketAesKeyError, error);
    keys.step();
    check(keys.result(handle, result) && result.outcome == KeyOutcome::Refused && result.code == 1 && sent.size() == 1,
        "a persistent refusal is final after one request");

    // Silence times out, three times, and an answer that comes late counts as a stray.
    sent.clear();
    handle = keys.request(file, gid);
    for (int i = 0; i < 400 && !keys.result(handle, result); ++i) {
        keys.step();
        clock.advance(25);
    }
    check(result.outcome == KeyOutcome::Timeout && sent.size() == 3, "no answer times out after three requests",
        std::to_string(sent.size()) + " requests, " + keyOutcomeName(result.outcome));
    std::vector<uint8_t> late(sent.front().begin() + 36, sent.front().begin() + 40);
    late.resize(20, 7);
    keys.packet(kPacketAesKey, late);
    check(keys.strays() == 1, "a late key is a stray, not a result");

    // A key of the wrong length is final, and a wrong-sized error too.
    sent.clear();
    handle = keys.request(file, gid);
    keys.step();
    std::vector<uint8_t> shortKey(sent.back().begin() + 36, sent.back().begin() + 40);
    shortKey.resize(12, 1);
    keys.packet(kPacketAesKey, shortKey);
    keys.step();
    check(keys.result(handle, result) && result.outcome == KeyOutcome::Truncated, "a short key is refused, not retried");
}

void testPlays(const std::vector<uint8_t>& tone, const std::vector<int16_t>& ref)
{
    AudioPlayerOptions options;
    options.normalize = false;
    Rig rig(options);
    std::string uri = rig.add(1, tone, 6000);
    rig.player.load(uri, 6000, 0, true);
    bool started = rig.pumpUntil([&] { return rig.sink.playing(); }, 5000);
    check(started, "a track starts playing", std::to_string(rig.clock.monotonicMs()) + " ms");
    check(rig.sink.rate() == 44100 && rig.sink.channels() == 2, "the sink opens at the file's 44.1 kHz stereo");
    rig.pumpUntil([&] { return rig.player.position() >= 2000; }, 10000);
    int64_t at = rig.player.position();
    check(at >= 2000 && at < 2100, "the position follows the frames played", std::to_string(at) + " ms");
    bool ended = rig.pumpUntil([&] { return rig.player.ended(); }, 10000);
    check(ended, "the track ends");
    size_t frames = rig.sink.samples().size() / 2;
    check(frames >= ref.size() / 2 && frames <= ref.size() / 2 + 8192, "every frame reaches the sink, then silence",
        std::to_string(frames) + " of " + std::to_string(ref.size() / 2));
    check(rig.sink.samples().size() >= ref.size() && !memcmp(rig.sink.samples().data(), ref.data(), ref.size() * 2),
        "the samples are what the decoder makes of the file alone");
    check(rig.keys.requests == 1, "one key request", std::to_string(rig.keys.requests));
    check(rig.service.paths.size() >= 2 && rig.service.paths[1].find("/storage-resolve/v2/files/audio/interactive/1/") == 0,
        "storage-resolve v2 with the 160 kbit/s format", rig.service.paths.size() > 1 ? rig.service.paths[1] : "");
    auto history = rig.player.history();
    check(rig.player.current().outcome == "played" || (!history.empty() && history.back().outcome == "played"), "the load is counted as played");
    check(rig.player.underruns() == 0, "no underruns", std::to_string(rig.player.underruns()));
    for (auto& line : rig.lines) {
        if (line.find("cdn-a") != std::string::npos || line.find("fake-token") != std::string::npos || line.find(rig.fileHex(uri)) != std::string::npos
            || line.find(uri.substr(14)) != std::string::npos) {
            check(false, "no url, token, file id or track id in the log", line);
            return;
        }
    }
    check(true, "no url, token, file id or track id in the log");
}

// The tone through AudioTrace: the levels it reports, the bass band, silence, and nothing when idle.
void testTraceMeter()
{
    AudioTrace trace;
    trace.begin(44100, 2);
    std::vector<int16_t> block(44100 * 2);
    auto fill = [&](double hz, double amplitude) {
        for (size_t i = 0; i < 44100; ++i) {
            auto value = static_cast<int16_t>(amplitude * std::sin(2 * 3.14159265358979 * hz * static_cast<double>(i) / 44100.0));
            block[i * 2] = value;
            block[i * 2 + 1] = 0;
        }
    };
    AudioTrace::Context context;
    context.gain = 0.5f;
    context.sinkQueued = 3000;
    fill(60, 10000);
    trace.add(block.data(), 44100);
    std::string low = trace.take(1000, true, context);
    check(low.find("L peak -10.3 rms -13.3 bass -") != std::string::npos, "a 60 Hz tone reads -10.3 dBFS peak and -13.3 rms", low);
    check(low.find("R peak silent rms silent bass silent") != std::string::npos, "an empty side reads silent", low);
    check(low.find("clipped 0, gain 0.500, AX ring 3000 frames") != std::string::npos, "the player's numbers are on the line", low);
    auto bassOf = [](const std::string& line) {
        size_t at = line.find("bass ");
        return at == std::string::npos ? 99.0 : atof(line.c_str() + at + 5);
    };
    fill(3000, 10000);
    trace.add(block.data(), 44100);
    std::string high = trace.take(2000, true, context);
    check(bassOf(low) > -15.0 && bassOf(low) < -13.0, "60 Hz mostly passes the bass band", std::to_string(bassOf(low)));
    check(bassOf(high) < -40.0, "3 kHz is well under the bass band", high);
    check(trace.take(3000, false, context).empty(), "nothing fed and not playing makes no line");
    std::string idle = trace.take(4000, true, context);
    check(idle.find("0 frames fed, L peak silent") != std::string::npos, "playing with nothing fed says so", idle);
    check(AudioTrace::dbfs(32768) == "0.0" && AudioTrace::dbfs(0) == "silent", "full scale is 0.0 and zero is silent");
    check(trace.due(4999) == false && trace.due(5000), "a line is due every second");
}

void testAudioTrace(const std::vector<uint8_t>& tone)
{
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.ended(); }, 20000);
        check(!rig.logged("audio: trace"), "no trace lines unless CONNECT_AUDIO_TRACE is on");
    }
    AudioPlayerOptions options;
    options.trace = true;
    Rig rig(options);
    std::string uri = rig.add(1, tone, 6000);
    rig.player.load(uri, 6000, 0, true);
    rig.pumpUntil([&] { return rig.player.ended(); }, 20000);
    int lines = 0;
    bool shape = true;
    std::string sample;
    for (auto& line : rig.lines) {
        if (line.find("audio: trace") != 0)
            continue;
        ++lines;
        sample = line;
        for (const char* part : { " frames fed, L peak ", " bass ", ", R peak ", " dBFS, clipped 0, gain 1.000, AX ring ", " frames, decoded waiting ", ", late AX frames 0, underruns 0" })
            shape = shape && line.find(part) != std::string::npos;
    }
    check(lines >= 4 && lines <= 8, "about one trace line a second over a six second track", std::to_string(lines));
    check(shape, "every trace line has the levels, the clip count, the gain, the ring fill and the late count", sample);
    check(rig.logged("peak -"), "the levels are dBFS", sample);

    // A file that claims a peak far under the real one gets a gain that clips the tone, and the trace counts it.
    Rig hot(options);
    std::string loud = hot.add(1, tone, 6000, 12.0f, 0.01f);
    hot.player.load(loud, 6000, 0, true);
    hot.pumpUntil([&] { return hot.player.ended(); }, 20000);
    bool clipped = false;
    for (auto& line : hot.lines) {
        if (line.find("audio: trace") == 0 && line.find("clipped 0,") == std::string::npos)
            clipped = true;
    }
    check(clipped, "samples clipped by the gain show in the trace");
}

void testNormalization(const std::vector<uint8_t>& tone, const std::vector<int16_t>&)
{
    Rig rig;
    std::string uri = rig.add(1, tone, 6000, -6.0f, 0.5f);
    rig.player.load(uri, 6000, 0, true);
    rig.pumpUntil([&] { return rig.player.ended(); }, 20000);
    auto half = referenceDecode(tone, std::pow(10.0f, -6.0f / 20.0f));
    check(rig.sink.samples().size() >= half.size() && !memcmp(rig.sink.samples().data(), half.data(), half.size() * 2),
        "the file's -6 dB gain is applied");
    check(rig.logged("track gain -6.00 dB"), "the gain is logged");
}

void testCountryWait(const std::vector<uint8_t>& tone)
{
    // The first load after a sign-in waits for the country code, then goes on.
    {
        Rig rig;
        rig.country.clear();
        std::string uri = rig.add(1, tone, 6000);
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return false; }, 1000);
        check(rig.logged("waits up to 5 s for the country code") && !rig.logged("metadata in"), "a load waits for the country code");
        rig.country = "US";
        rig.pumpUntil([&] { return rig.player.ended(); }, 20000);
        check(rig.player.ended() && !rig.logged("goes on with no country code"), "and plays once it's known");
    }
    {
        Rig rig;
        rig.country.clear();
        std::string uri = rig.add(1, tone, 6000);
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.ended(); }, 30000);
        check(rig.logged("goes on with no country code, country rules left out") && rig.player.ended(),
            "with no country after 5 s the load goes on and plays");
    }
}

void testKeyRefusals(const std::vector<uint8_t>& tone)
{
    struct Case {
        FakeKeys::Mode mode;
        uint16_t code;
        PlayerFailure::Kind kind;
        int requests;
        const char* what;
    };
    Case cases[] = {
        { FakeKeys::Mode::Refuse, 1, PlayerFailure::Kind::KeyRefused, 1, "a 0x0001 refusal skips after one request" },
        { FakeKeys::Mode::Refuse, 2, PlayerFailure::Kind::KeyRefused, 3, "a 0x0002 refusal skips after three requests" },
        { FakeKeys::Mode::Refuse, 9, PlayerFailure::Kind::KeyRefused, 1, "an unknown code skips after one request" },
        { FakeKeys::Mode::Silent, 0, PlayerFailure::Kind::KeyTimeout, 6, "no answer asks again once, then skips after six requests" },
        { FakeKeys::Mode::Truncated, 0, PlayerFailure::Kind::KeyBadAnswer, 1, "a short key skips after one request" },
    };
    for (auto& c : cases) {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.keys.modes[rig.fileHex(uri)] = c.mode;
        rig.keys.codes[rig.fileHex(uri)] = c.code;
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 20000);
        PlayerFailure failure = rig.player.failure();
        bool ok = failure.kind == c.kind && failure.code == c.code && rig.keys.requests == c.requests && rig.cdn.requests == 0
            && rig.sink.writtenFrames() == 0;
        check(ok, c.what,
            std::string(playerFailureName(failure.kind)) + ", code " + std::to_string(failure.code) + ", " + std::to_string(rig.keys.requests)
                + " requests, " + std::to_string(rig.cdn.requests) + " CDN requests");
        // Nothing asks again after that.
        int before = rig.keys.requests;
        for (int i = 0; i < 500; ++i)
            rig.pump();
        check(rig.keys.requests == before, "and nothing asks for that key again");
    }
    // A transient refusal followed by the key plays.
    Rig rig;
    std::string uri = rig.add(1, tone, 6000);
    rig.keys.modes[rig.fileHex(uri)] = FakeKeys::Mode::TransientThenGive;
    rig.player.load(uri, 6000, 0, true);
    check(rig.pumpUntil([&] { return rig.sink.playing(); }, 10000) && rig.keys.requests == 2, "a 0x0002 then a key plays",
        std::to_string(rig.keys.requests) + " requests");
}

void testUnavailable(const std::vector<uint8_t>& tone)
{
    Rig rig;
    std::string uri = rig.add(1, tone, 6000);
    rig.service.tracks[uri].forbidden = "US";
    rig.player.load(uri, 6000, 0, true);
    rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 5000);
    check(rig.player.failure().kind == PlayerFailure::Kind::Unavailable && rig.keys.requests == 0, "a forbidden country fails with no key request");

    Rig noFile;
    uri = noFile.add(1, tone, 6000);
    noFile.service.tracks[uri].noFile = true;
    noFile.player.load(uri, 6000, 0, true);
    noFile.pumpUntil([&] { return noFile.player.failure().kind != PlayerFailure::Kind::None; }, 5000);
    check(noFile.player.failure().kind == PlayerFailure::Kind::NoFile, "a track with no Ogg file fails");

    Rig restricted;
    uri = restricted.add(1, tone, 6000);
    restricted.service.storageKind = 3;
    restricted.player.load(uri, 6000, 0, true);
    restricted.pumpUntil([&] { return restricted.player.failure().kind != PlayerFailure::Kind::None; }, 5000);
    check(restricted.player.failure().kind == PlayerFailure::Kind::Unavailable, "storage-resolve's RESTRICTED fails");

    Rig episode;
    uri = episode.add(1, tone, 6000, 0, 1, true);
    episode.player.load(uri, 6000, 0, true);
    check(episode.pumpUntil([&] { return episode.sink.playing(); }, 10000) && episode.service.metadataCalls == 1,
        "an episode plays through the same player, its metadata as EPISODE_V4");

    Rig gone;
    uri = gone.add(1, tone, 6000, 0, 1, true);
    gone.service.tracks[uri].forbidden = "US";
    gone.player.load(uri, 6000, 0, true);
    gone.pumpUntil([&] { return gone.player.failure().kind != PlayerFailure::Kind::None; }, 5000);
    check(gone.player.failure().kind == PlayerFailure::Kind::Unavailable && gone.keys.requests == 0, "an episode's restriction at field 75 fails it");
}

void testCdn(const std::vector<uint8_t>& tone, const std::vector<int16_t>& ref)
{
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.cdn.failures = { 500, 0 };
        rig.player.load(uri, 6000, 0, true);
        bool played = rig.pumpUntil([&] { return rig.sink.playing(); }, 10000);
        check(played && rig.player.current().retries == 2, "a 500 and no answer are tried again on the same url",
            std::to_string(rig.player.current().retries) + " retries");
    }
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.cdn.broken["https://cdn-a.test/audio/" + rig.fileHex(uri)] = 403;
        rig.player.load(uri, 6000, 0, true);
        check(rig.pumpUntil([&] { return rig.sink.playing(); }, 10000) && rig.logged("moves to CDN url 2"), "a 403 moves to the next url");
    }
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        std::string hex = rig.fileHex(uri);
        rig.cdn.broken["https://cdn-a.test/audio/" + hex] = 404;
        rig.cdn.broken["https://cdn-b.test/audio/" + hex] = 404;
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 30000);
        check(rig.player.failure().kind == PlayerFailure::Kind::Network && rig.service.storageCalls == 2,
            "every url failing asks storage-resolve once more, then skips", std::to_string(rig.service.storageCalls) + " resolves");
    }
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.service.v2Status = 404;
        rig.player.load(uri, 6000, 0, true);
        check(rig.pumpUntil([&] { return rig.sink.playing(); }, 10000) && rig.logged("storage-resolve v1 answered 200"),
            "storage-resolve falls back to v1");
    }
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.cdn.badRange = true;
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 30000);
        check(rig.player.failure().kind == PlayerFailure::Kind::Network && rig.sink.writtenFrames() == 0,
            "a Content-Range that doesn't match is never used");
    }
    {
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.cdn.fullFile = true;
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 30000);
        check(rig.player.failure().kind == PlayerFailure::Kind::Network, "a 200 with the whole file isn't taken for a range");
    }
    {
        // A wrong key decrypts to noise, which isn't Ogg.
        Rig rig;
        std::string uri = rig.add(1, tone, 6000);
        rig.keys.keys[rig.fileHex(uri)][3] ^= 0x40;
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 10000);
        check(rig.player.failure().kind == PlayerFailure::Kind::BadStream && rig.sink.writtenFrames() == 0, "a wrong key is a bad stream, not noise");
    }
    (void)ref;
}

void testHostile(const std::vector<uint8_t>& tone)
{
    // Pages with garbage after the headers: the player stops on them, plays nothing it can't trust,
    // and never crashes.
    srand(7);
    int stopped = 0, played = 0;
    for (int round = 0; round < 40; ++round) {
        auto bad = tone;
        size_t from = 4000 + static_cast<size_t>(rand()) % (bad.size() - 4000);
        size_t count = 1 + static_cast<size_t>(rand()) % 400;
        for (size_t i = from; i < bad.size() && i < from + count; ++i)
            bad[i] = static_cast<uint8_t>(rand());
        if (round % 4 == 0)
            bad.resize(from);
        Rig rig;
        std::string uri = rig.add(1, bad, 6000);
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.ended() || rig.player.failure().kind != PlayerFailure::Kind::None; }, 20000);
        if (rig.player.failure().kind != PlayerFailure::Kind::None)
            ++stopped;
        else if (rig.player.ended())
            ++played;
    }
    check(stopped + played == 40, "40 damaged files each end or stop", std::to_string(played) + " ended, " + std::to_string(stopped) + " stopped");

    // Headers that lie: a channel count past two, a rate of 0, a lacing table past the page.
    struct Lie {
        size_t at;
        uint8_t value;
        const char* what;
    };
    size_t packet = 27 + tone[26];
    Lie lies[] = {
        { packet + 11, 6, "six channels are refused" },
        { packet + 12, 0, "a zero rate is refused" },
    };
    for (auto& lie : lies) {
        auto bad = tone;
        bad[lie.at] = lie.value;
        if (lie.at == packet + 12)
            bad[packet + 13] = bad[packet + 14] = bad[packet + 15] = 0;
        putLe32(bad.data() + 22, 0);
        OggPageInfo page;
        readOggPage(tone.data(), tone.size(), page);
        putLe32(bad.data() + 22, oggCrc(bad.data(), page.size));
        Rig rig;
        std::string uri = rig.add(1, bad, 6000);
        rig.player.load(uri, 6000, 0, true);
        rig.pumpUntil([&] { return rig.player.failure().kind != PlayerFailure::Kind::None; }, 10000);
        check(rig.player.failure().kind == PlayerFailure::Kind::BadStream && rig.sink.writtenFrames() == 0, lie.what);
    }
}

void testSeekAndPause(const std::vector<uint8_t>& tone, const std::vector<int16_t>& ref)
{
    AudioPlayerOptions options;
    options.normalize = false;
    Rig rig(options);
    std::string uri = rig.add(1, tone, 6000);
    rig.player.load(uri, 6000, 0, true);
    rig.pumpUntil([&] { return rig.player.position() >= 1000; }, 10000);

    rig.player.pause();
    rig.pump();
    rig.pump();
    int64_t pausedAt = rig.player.position();
    uint64_t played = rig.sink.playedFrames();
    for (int i = 0; i < 100; ++i)
        rig.pump();
    check(!rig.sink.playing() && rig.sink.playedFrames() == played && rig.player.position() == pausedAt, "pause stops the sink and the position");
    rig.player.play();
    rig.pumpUntil([&] { return rig.player.position() > pausedAt + 200; }, 5000);
    check(rig.sink.playing(), "play goes on from there");

    rig.sink.clearSamples();
    rig.player.seek(3000);
    check(rig.player.position() == 3000, "the position is the seek's at once", std::to_string(rig.player.position()));
    rig.pumpUntil([&] { return rig.sink.playing() && rig.sink.samples().size() >= 4410 * 2; }, 5000);
    long found = matchAt(rig.sink.samples(), 0, ref, 132300, 0, 4410);
    check(found == 132300, "after a seek in the window the samples start at 3 s exactly", std::to_string(found));
    rig.pumpUntil([&] { return rig.player.position() >= 3500; }, 5000);
    int64_t at = rig.player.position();
    check(at >= 3500 && at < 3600, "the position goes on from the seek", std::to_string(at));

    rig.player.seek(9999);
    check(rig.player.position() == 6000, "a seek past the end stops at the duration");
    check(rig.pumpUntil([&] { return rig.player.ended(); }, 5000), "and the track ends");
}

void testBisection(const std::vector<uint8_t>& tone)
{
    // Twenty copies is two minutes, far past a five second window.
    auto longOgg = repeatOgg(tone, 20);
    auto ref = referenceDecode(longOgg);
    AudioPlayerOptions options;
    options.normalize = false;
    options.bufferSeconds = 5;
    Rig rig(options);
    std::string uri = rig.add(1, longOgg, 120000);
    rig.player.load(uri, 120000, 0, true);
    rig.pumpUntil([&] { return rig.player.position() >= 500; }, 10000);
    int before = rig.cdn.requests;
    rig.sink.clearSamples();
    rig.player.seek(100000);
    rig.pumpUntil([&] { return rig.sink.playing() && rig.sink.samples().size() >= 4410 * 2; }, 10000);
    int probes = rig.cdn.requests - before;
    // A straight decode makes a few hundred frames more at each join of the copies than their
    // granules count, so where 100 s is in ref moves by that much per join.
    long span = 264600;
    long drift = (static_cast<long>(ref.size() / 2) - 20 * span) / 19;
    long expect = 4410000 + (4410000 / span) * drift;
    long found = matchAt(rig.sink.samples(), 0, ref, static_cast<size_t>(expect), 4096, 4410);
    check(found >= 0 && std::labs(found - expect) <= 2048, "a seek past the window lands within 50 ms of 100 s",
        std::to_string(found - expect) + " frames off, " + std::to_string(probes) + " requests");
    check(probes <= kSeekProbes + 3, "in a few range requests", std::to_string(probes));
    int64_t at = rig.player.position();
    check(at >= 100000 && at < 100300, "the position after it", std::to_string(at));

    // A seek back into the start goes by the index.
    rig.sink.clearSamples();
    rig.player.seek(2000);
    rig.pumpUntil([&] { return rig.sink.playing() && rig.sink.samples().size() >= 4410 * 2; }, 10000);
    found = matchAt(rig.sink.samples(), 0, ref, 88200, 4096, 4410);
    check(found >= 0 && std::labs(found - 88200) <= 2048, "a seek back to 2 s", std::to_string(found));
}

void testGapless(const std::vector<uint8_t>& tone, const std::vector<int16_t>& ref)
{
    AudioPlayerOptions options;
    options.normalize = false;
    Rig rig(options);
    std::string first = rig.add(1, tone, 6000);
    std::string second = rig.add(2, tone, 6000);
    rig.player.load(first, 6000, 0, true);
    rig.pumpUntil([&] { return rig.player.position() >= 1000; }, 10000);
    rig.player.preload(second, 6000);
    bool ended = rig.pumpUntil([&] { return rig.player.ended(); }, 20000);
    check(ended, "the first track ends");
    // The device loads the next track at 0 when the first ends.
    rig.player.load(second, 6000, 0, true);
    int64_t at = rig.player.position();
    check(at < 200, "the second picks up at its start", std::to_string(at));
    rig.pumpUntil([&] { return rig.player.ended(); }, 20000);
    size_t frames = ref.size() / 2;
    const auto& got = rig.sink.samples();
    bool joined = got.size() >= ref.size() * 2 && !memcmp(got.data(), ref.data(), ref.size() * 2)
        && !memcmp(got.data() + ref.size(), ref.data(), ref.size() * 2);
    check(joined, "the second follows the first with no gap and nothing between",
        std::to_string(got.size() / 2) + " frames for " + std::to_string(2 * frames));
    check(rig.sink.opens() == 1, "the sink stays open across the two", std::to_string(rig.sink.opens()));
    check(rig.keys.requests == 2, "a key for each");

    // Next while the preloaded track waits in the ring behind the playing one starts it at once.
    Rig skip(options);
    first = skip.add(1, tone, 6000);
    second = skip.add(2, tone, 6000);
    skip.player.load(first, 6000, 0, true);
    skip.pumpUntil([&] { return skip.player.position() >= 500; }, 10000);
    skip.player.preload(second, 6000);
    bool queuedUp = skip.pumpUntil([&] { return skip.logged("load 2 first audio decoded"); }, 5000);
    int64_t left = 6000 - skip.player.position();
    check(queuedUp && left > 1000, "the next track is in the ring with the first still playing", std::to_string(left) + " ms left");
    skip.player.load(second, 6000, 0, true);
    skip.pumpUntil([&] { return skip.player.position() >= 1000; }, 1500);
    check(skip.player.position() >= 1000, "Next plays the next track at once, not after the first one's tail",
        std::to_string(skip.player.position()) + " ms");

    // A load of something else drops the preload.
    Rig other(options);
    first = other.add(1, tone, 6000);
    second = other.add(2, tone, 6000);
    std::string third = other.add(3, tone, 6000);
    other.player.load(first, 6000, 0, true);
    other.pumpUntil([&] { return other.player.position() >= 500; }, 10000);
    other.player.preload(second, 6000);
    other.pumpUntil([&] { return other.keys.requests == 2; }, 5000);
    other.player.load(third, 6000, 0, true);
    other.pumpUntil([&] { return other.player.position() >= 500; }, 10000);
    auto history = other.player.history();
    bool dropped = false;
    for (auto& load : history)
        dropped = dropped || load.outcome == "not played";
    check(dropped && other.player.position() >= 500, "a different load drops the preloaded track and plays");
}

void testHome(const std::vector<uint8_t>& tone)
{
    Rig rig;
    std::string uri = rig.add(1, tone, 6000);
    rig.player.load(uri, 6000, 0, true);
    rig.pumpUntil([&] { return rig.player.position() >= 1000; }, 10000);
    rig.sink.setForeground(false);
    rig.pump();
    check(rig.player.foregroundChange() == -1, "HOME taking the audio is reported once");
    check(rig.player.foregroundChange() == 0, "and only once");
    rig.player.pause();
    rig.pump();
    check(!rig.sink.playing(), "the sink is paused while HOME has it");
    rig.sink.setForeground(true);
    rig.pump();
    check(rig.player.foregroundChange() == 1, "the audio coming back is reported");

    // A sink that won't open leaves the audio thread idle between tries.
    Rig refused;
    refused.sink.setFailOpen(true);
    std::string second = refused.add(1, tone, 6000);
    refused.player.load(second, 6000, 0, true);
    refused.pumpUntil([&] { return refused.sink.openTries() > 0; }, 5000);
    int tries = refused.sink.openTries();
    bool busy = false;
    for (int i = 0; i < 50; ++i)
        busy = refused.player.audioStep() || busy;
    check(tries == 1 && !busy && refused.sink.openTries() == tries, "a sink that didn't open isn't tried again at once and the thread sleeps",
        std::to_string(refused.sink.openTries()));
    check(refused.player.failure().kind == PlayerFailure::Kind::None, "one failed open isn't a failure yet");
    for (int i = 0; i < 3; ++i) {
        refused.clock.advance(600);
        refused.player.audioStep();
    }
    check(refused.sink.openTries() == 4 && refused.player.failure().kind == PlayerFailure::Kind::NoAudioOutput,
        "four failed opens in a row are NoAudioOutput", std::to_string(refused.sink.openTries()));
    refused.player.load(second, 6000, 0, true);
    check(refused.player.failure().kind == PlayerFailure::Kind::None, "a load after that gives the sink new tries before NoAudioOutput");
    refused.sink.setFailOpen(false);
    refused.clock.advance(600);
    refused.pumpUntil([&] { return refused.sink.isOpen(); }, 2000);
    check(refused.sink.isOpen() && refused.logged("the sink opened after failing"), "and opens once it can");
    check(refused.player.failure().kind == PlayerFailure::Kind::None, "and the failure goes with it");
}

void testMemory(const std::vector<uint8_t>& tone)
{
    // Half an hour of one stream at the defaults, with the next track preloaded near its end.
    auto longOgg = repeatOgg(tone, 300);
    AudioPlayerOptions options;
    Rig rig(options);
    rig.sink.keepSamples(false);
    std::string first = rig.add(1, longOgg, 1800000);
    std::string second = rig.add(2, tone, 6000);
    rig.player.load(first, 1800000, 0, true);
    bool preloaded = false;
    size_t budget = AudioPlayer::memoryBudget(160, 30);
    uint64_t until = rig.clock.monotonicMs() + 1900000;
    while (!rig.player.ended() && rig.clock.monotonicMs() < until) {
        rig.pump(50);
        if (!preloaded && rig.player.position() >= 1800000 - kPreloadAheadMs) {
            rig.player.preload(second, 6000);
            preloaded = true;
        }
    }
    size_t peak = rig.player.memoryPeak();
    check(rig.player.ended() && rig.sink.writtenFrames() >= 300ull * 264600, "half an hour plays to its end",
        std::to_string(rig.sink.writtenFrames() / 44100) + " s written");
    check(peak <= budget, "the player never holds more than its budget",
        std::to_string(peak / 1024) + " KB of " + std::to_string(budget / 1024) + " KB");
    check(rig.cdn.largest <= kChunkBytes, "no CDN answer is bigger than a chunk");
    check(rig.player.underruns() == 0, "no underruns over half an hour", std::to_string(rig.player.underruns()));
    printf("     30 min: peak %zu KB, budget %zu KB, %d CDN requests, %llu bytes\n", peak / 1024, budget / 1024, rig.cdn.requests,
        static_cast<unsigned long long>(rig.cdn.bytesServed));
    size_t at320 = AudioPlayer::memoryBudget(320, 60);
    check(at320 < 4 * 1024 * 1024, "the most the settings allow stays under 4 MiB", std::to_string(at320 / 1024) + " KB");
}

// A thread per job, joined at stop.
class ThreadExecutor : public Executor {
public:
    ~ThreadExecutor() override { stop(); }
    bool post(Row, std::function<void()> job) override
    {
        m_threads.emplace_back(std::move(job));
        return true;
    }
    void stop() override
    {
        for (auto& thread : m_threads) {
            if (thread.joinable())
                thread.join();
        }
    }

private:
    std::vector<std::thread> m_threads;
};

// A sink whose foreground() holds the audio thread while the gate is shut, and which notes a close
// that comes while the thread is in there.
class GateSink : public FakeAudioSink {
public:
    std::atomic<bool> shut { false };
    std::atomic<bool> inside { false };
    std::atomic<bool> closed { false };
    std::atomic<bool> closedUnderThread { false };

    bool foreground() override
    {
        while (shut) {
            inside = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        inside = false;
        return true;
    }
    void close() override
    {
        if (inside)
            closedUnderThread = true;
        closed = true;
        FakeAudioSink::close();
    }
};

void testShutdown()
{
    FakeClock clock;
    FakeCdn cdn;
    GateSink sink;
    ThreadExecutor executor;
    std::vector<std::string> lines;
    std::mutex linesLock;
    {
        AudioPlayer player({ cdn, clock, sink }, AudioPlayerOptions(), [&](const std::string& line) {
            std::lock_guard<std::mutex> locker(linesLock);
            lines.push_back(line);
        });
        sink.shut = true;
        check(player.start(executor), "shutdown: the threads start");
        for (int i = 0; i < 2000 && !sink.inside; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(sink.inside.load(), "shutdown: the audio thread is held in the sink");
        // The fake clock makes stopThreads' second pass at once, so the thread is still in there.
        std::atomic<bool> stopped { true };
        std::thread closer([&] { stopped = player.shutdown(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(!sink.closed, "shutdown: the sink stays open while the audio thread is in it");
        sink.shut = false;
        closer.join();
        check(sink.closed && !sink.closedUnderThread && !stopped, "shutdown: the sink closes after the thread ends, and the late stop is reported");
        std::lock_guard<std::mutex> locker(linesLock);
        bool said = false;
        for (auto& line : lines)
            said = said || line.find("the sink closes once they end") != std::string::npos;
        check(said, "shutdown: the wait is logged");
    }
    executor.stop();

    // The player goes only once a loop held in the sink is out.
    GateSink held;
    ThreadExecutor rows;
    std::atomic<bool> gone { false };
    auto player = std::make_unique<AudioPlayer>(AudioPlayer::Parts { cdn, clock, held }, AudioPlayerOptions(), [](const std::string&) { });
    held.shut = true;
    player->start(rows);
    for (int i = 0; i < 2000 && !held.inside; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::thread dropper([&] {
        player.reset();
        gone = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(held.inside && !gone, "shutdown: the player isn't freed while a loop is in it");
    held.shut = false;
    dropper.join();
    rows.stop();
    check(gone.load(), "shutdown: and is once the loop is out");
}

} // namespace

int main()
{
    auto tone = readFile("test/vectors/tone.ogg");
    if (tone.size() < 1000) {
        printf("FAIL test/vectors/tone.ogg isn't there\n");
        return 1;
    }
    srand(1);
    auto ref = referenceDecode(tone);
    check(ref.size() / 2 >= 264000 && ref.size() / 2 <= 266000, "tone.ogg decodes to six seconds", std::to_string(ref.size() / 2));
    testPieces(tone);
    testKeyClient();
    testPlays(tone, ref);
    testNormalization(tone, ref);
    testTraceMeter();
    testAudioTrace(tone);
    testCountryWait(tone);
    testKeyRefusals(tone);
    testUnavailable(tone);
    testCdn(tone, ref);
    testHostile(tone);
    testSeekAndPause(tone, ref);
    testBisection(tone);
    testGapless(tone, ref);
    testHome(tone);
    testMemory(tone);
    testShutdown();
    printf("%s\n", failures ? "some failed" : "all passed");
    return failures ? 1 : 0;
}
