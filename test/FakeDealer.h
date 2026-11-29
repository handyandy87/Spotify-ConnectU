// The service as the Connect device sees it, all in memory: a TlsConnector whose streams are the
// dealer's side of a WebSocket, and an HttpClient that answers apresolve, login5 and spclient. The
// test reads what the device sent and pushes what a phone would. Nothing in here is a real account's.
#pragma once

#include "Base64.h"
#include "ConnectProto.h"
#include "HttpClient.h"
#include "Json.h"
#include "Login5.h"
#include "Net.h"
#include "Protobuf.h"
#include "TrackFiles.h"
#include "WebSocket.h"
#include "fake/FakeClock.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <zlib.h>

namespace App {

inline std::vector<uint8_t> gzipBytes(const std::string& text)
{
    z_stream stream { };
    deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    std::vector<uint8_t> out(deflateBound(&stream, text.size()) + 32);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
    stream.avail_in = static_cast<uInt>(text.size());
    stream.next_out = out.data();
    stream.avail_out = static_cast<uInt>(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
}

// spotify:track: and 22 digits, which are base62.
inline std::string fakeTrackUri(int n)
{
    char digits[32];
    snprintf(digits, sizeof(digits), "%022d", n);
    return std::string("spotify:track:") + digits;
}

// An unmasked frame, as a server sends.
inline std::vector<uint8_t> serverFrame(WsOpcode opcode, const std::string& payload, bool fin = true)
{
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>((fin ? 0x80 : 0) | static_cast<uint8_t>(opcode)));
    size_t size = payload.size();
    if (size < 126)
        out.push_back(static_cast<uint8_t>(size));
    else if (size < 65536) {
        out.push_back(126);
        out.push_back(static_cast<uint8_t>(size >> 8));
        out.push_back(static_cast<uint8_t>(size));
    } else {
        out.push_back(127);
        for (int i = 7; i >= 0; --i)
            out.push_back(static_cast<uint8_t>(static_cast<uint64_t>(size) >> (8 * i)));
    }
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

// One dealer connection, the server's half.
struct FakeDealerLink {
    std::string requestLine;
    std::string upgradeRequest;
    bool upgraded { false };
    bool closed { false };
    // The status the upgrade gets: 101, or a refusal.
    int upgradeStatus { 101 };
    std::string connectionId;
    bool answerPings { true };
    std::vector<uint8_t> toClient;
    std::vector<uint8_t> fromClient;
    std::vector<std::string> texts;
    int pings { 0 };
    bool clientClosed { false };

    void send(const std::vector<uint8_t>& bytes) { toClient.insert(toClient.end(), bytes.begin(), bytes.end()); }
    void sendText(const std::string& text) { send(serverFrame(WsOpcode::Text, text)); }
    // The replies the device sent, by key.
    std::map<std::string, bool> replies() const
    {
        std::map<std::string, bool> out;
        for (auto& text : texts) {
            JsonValue value;
            if (parseJson(text, value) && value["type"].string() == "reply")
                out[value["key"].string()] = value["payload"]["success"].boolean();
        }
        return out;
    }

    void take(const uint8_t* data, size_t size)
    {
        fromClient.insert(fromClient.end(), data, data + size);
        if (!upgraded) {
            std::string text(fromClient.begin(), fromClient.end());
            size_t end = text.find("\r\n\r\n");
            if (end == std::string::npos)
                return;
            upgradeRequest = text.substr(0, end);
            requestLine = text.substr(0, text.find("\r\n"));
            fromClient.erase(fromClient.begin(), fromClient.begin() + static_cast<long>(end + 4));
            std::string key;
            size_t at = upgradeRequest.find("Sec-WebSocket-Key: ");
            if (at != std::string::npos)
                key = upgradeRequest.substr(at + 19, upgradeRequest.find("\r\n", at) - at - 19);
            if (upgradeStatus != 101) {
                std::string answer = "HTTP/1.1 " + std::to_string(upgradeStatus) + " Refused\r\nContent-Length: 0\r\n\r\n";
                toClient.insert(toClient.end(), answer.begin(), answer.end());
                closed = true;
                return;
            }
            std::string answer = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "
                + webSocketAccept(key) + "\r\n\r\n";
            toClient.insert(toClient.end(), answer.begin(), answer.end());
            upgraded = true;
            if (!connectionId.empty())
                sendText("{\"type\":\"message\",\"method\":\"PUT\",\"uri\":\"hm://pusher/v1/connections/" + connectionId
                    + "\",\"headers\":{\"Spotify-Connection-Id\":\"" + connectionId + "\"}}");
        }
        // Client frames: final, masked.
        while (fromClient.size() >= 6) {
            uint8_t opcode = fromClient[0] & 0x0f;
            size_t size = fromClient[1] & 0x7f;
            size_t header = 2;
            if (size == 126) {
                size = (static_cast<size_t>(fromClient[2]) << 8) | fromClient[3];
                header = 4;
            } else if (size == 127) {
                size = 0;
                for (int i = 0; i < 8; ++i)
                    size = (size << 8) | fromClient[2 + i];
                header = 10;
            }
            if (fromClient.size() < header + 4 + size)
                return;
            const uint8_t* mask = &fromClient[header];
            std::string payload(size, '\0');
            for (size_t i = 0; i < size; ++i)
                payload[i] = static_cast<char>(fromClient[header + 4 + i] ^ mask[i % 4]);
            fromClient.erase(fromClient.begin(), fromClient.begin() + static_cast<long>(header + 4 + size));
            if (opcode == static_cast<uint8_t>(WsOpcode::Text)) {
                texts.push_back(payload);
                if (payload.find("\"type\":\"ping\"") != std::string::npos) {
                    ++pings;
                    if (answerPings)
                        sendText("{\"type\":\"pong\"}");
                }
            } else if (opcode == static_cast<uint8_t>(WsOpcode::Close))
                clientClosed = true;
            else if (opcode == static_cast<uint8_t>(WsOpcode::Ping))
                send(serverFrame(WsOpcode::Pong, payload));
        }
    }
};

class FakeDealerStream : public TcpStream {
public:
    FakeDealerStream(std::shared_ptr<FakeDealerLink> link, FakeClock& clock)
        : m_link(std::move(link))
        , m_clock(clock)
    {
    }
    int read(uint8_t* buffer, size_t capacity, uint32_t timeoutMs) override
    {
        if (m_link->toClient.empty()) {
            if (m_link->closed)
                return -1;
            // Nothing to read: the time passes, as it would waiting on a socket.
            m_clock.advance(timeoutMs);
            return 0;
        }
        size_t size = std::min(capacity, m_link->toClient.size());
        memcpy(buffer, m_link->toClient.data(), size);
        m_link->toClient.erase(m_link->toClient.begin(), m_link->toClient.begin() + static_cast<long>(size));
        return static_cast<int>(size);
    }
    bool write(const uint8_t* data, size_t size) override
    {
        if (m_link->closed)
            return false;
        m_link->take(data, size);
        return true;
    }
    Endpoint peer() const override { return { }; }
    void close() override { m_link->closed = true; }

private:
    std::shared_ptr<FakeDealerLink> m_link;
    FakeClock& m_clock;
};

class FakeDealerConnector : public TlsConnector {
public:
    explicit FakeDealerConnector(FakeClock& clock)
        : m_clock(clock)
    {
    }
    std::unique_ptr<TcpStream> connect(const std::string& host, uint16_t port, uint32_t, std::string& error) override
    {
        hosts.push_back(host + ":" + std::to_string(port));
        if (refuseConnects > 0) {
            --refuseConnects;
            error = "connection refused";
            return nullptr;
        }
        auto link = std::make_shared<FakeDealerLink>();
        link->connectionId = "conn-" + std::to_string(++m_count);
        if (nextUpgradeStatus) {
            link->upgradeStatus = nextUpgradeStatus;
            nextUpgradeStatus = 0;
        }
        links.push_back(link);
        return std::make_unique<FakeDealerStream>(link, m_clock);
    }
    FakeDealerLink& link() { return *links.back(); }

    std::vector<std::shared_ptr<FakeDealerLink>> links;
    std::vector<std::string> hosts;
    int refuseConnects { 0 };
    int nextUpgradeStatus { 0 };

private:
    FakeClock& m_clock;
    int m_count { 0 };
};

// A PutStateRequest as the fake reads it back.
struct SeenPut {
    std::string connectionId;
    uint32_t reason { 0 };
    bool active { false };
    uint32_t lastCommandId { 0 };
    uint64_t volume { 0 };
    bool disableVolume { false };
    std::string trackUri;
    bool playing { false };
    bool paused { false };
    int64_t positionMs { 0 };
    // player_state.timestamp and the request's client_timestamp, unix ms.
    uint64_t timestamp { 0 };
    uint64_t clientTimestamp { 0 };
    uint32_t nextTracks { 0 };
    // sleep_timer's oneof: 0 none sent, 1 none, 2 a timestamp, 3 end of track.
    uint32_t sleep { 0 };
};

inline SeenPut readPut(const std::string& body, const std::string& connectionId)
{
    SeenPut out;
    out.connectionId = connectionId;
    auto data = reinterpret_cast<const uint8_t*>(body.data());
    uint64_t value = 0;
    if (protoFindVarint(data, body.size(), 5, value))
        out.reason = static_cast<uint32_t>(value);
    if (protoFindVarint(data, body.size(), 4, value))
        out.active = value;
    if (protoFindVarint(data, body.size(), 8, value))
        out.lastCommandId = static_cast<uint32_t>(value);
    if (protoFindVarint(data, body.size(), 12, value))
        out.clientTimestamp = value;
    ProtoField device, info, caps, player, track;
    if (protoFindBytes(data, body.size(), 2, device)) {
        if (protoFindBytes(device.data, device.size, 1, info)) {
            protoFindVarint(info.data, info.size, 2, out.volume);
            if (protoFindBytes(info.data, info.size, 4, caps) && protoFindVarint(caps.data, caps.size, 13, value))
                out.disableVolume = value;
        }
        if (protoFindBytes(device.data, device.size, 2, player)) {
            if (protoFindBytes(player.data, player.size, 7, track)) {
                ProtoField uri;
                if (protoFindBytes(track.data, track.size, 1, uri))
                    out.trackUri = protoText(uri);
            }
            if (protoFindVarint(player.data, player.size, 12, value))
                out.playing = value;
            if (protoFindVarint(player.data, player.size, 13, value))
                out.paused = value;
            if (protoFindVarint(player.data, player.size, 10, value))
                out.positionMs = static_cast<int64_t>(value);
            if (protoFindVarint(player.data, player.size, 1, value))
                out.timestamp = value;
            ProtoReader reader(player.data, player.size);
            ProtoField field;
            while (reader.next(field))
                out.nextTracks += field.number == 20;
            ProtoField sleep;
            if (protoFindBytes(player.data, player.size, 38, sleep)) {
                ProtoReader which(sleep.data, sleep.size);
                ProtoField kind;
                if (which.next(kind))
                    out.sleep = kind.number;
            }
        }
    }
    return out;
}

struct FakeDevice {
    std::string id;
    std::string name;
    uint32_t type;
    // Leave name and type out of device_info, or the whole device_info, the way the cluster does
    // for a device it has no description of.
    bool noName { false };
    bool noType { false };
    bool noInfo { false };
    // device_info's own id when it isn't the map key; "-" leaves it out.
    std::string infoId {};
    // device_info's deduplication_id, brand and model, and one entry of device_aliases; empty leaves each out.
    std::string dedupId {};
    std::string brand {};
    std::string model {};
    std::string aliasName {};
};

inline std::vector<uint8_t> encodeFakeCluster(const std::string& activeId, uint64_t timestamp, const std::vector<FakeDevice>& devices,
    const std::vector<uint8_t>* providedTrack = nullptr)
{
    ProtoWriter cluster;
    cluster.varint(1, timestamp);
    if (!activeId.empty())
        cluster.string(2, activeId);
    ProtoWriter player;
    player.varint(1, timestamp);
    if (providedTrack)
        player.bytes(7, *providedTrack);
    cluster.message(3, player);
    for (auto& device : devices) {
        ProtoWriter info;
        if (!device.noName)
            info.string(3, device.name);
        if (!device.noType)
            info.varint(7, device.type);
        if (device.infoId != "-")
            info.string(10, device.infoId.empty() ? device.id : device.infoId);
        if (!device.brand.empty())
            info.string(14, device.brand);
        if (!device.model.empty())
            info.string(15, device.model);
        if (!device.dedupId.empty())
            info.string(18, device.dedupId);
        if (!device.aliasName.empty()) {
            ProtoWriter alias;
            alias.varint(1, 1);
            alias.string(2, device.aliasName);
            ProtoWriter aliasEntry;
            aliasEntry.varint(1, 1);
            aliasEntry.message(2, alias);
            info.message(20, aliasEntry);
        }
        ProtoWriter entry;
        entry.string(1, device.id);
        if (!device.noInfo)
            entry.message(2, info);
        cluster.message(4, entry);
    }
    return cluster.data();
}

inline std::vector<uint8_t> encodeFakeTrack(const std::string& uri, int n)
{
    ProtoWriter track;
    track.string(2, "Song " + std::to_string(n));
    ProtoWriter album;
    uint8_t albumGid[16];
    memset(albumGid, 0x20 + (n & 0x0f), sizeof(albumGid));
    album.bytes(1, albumGid, sizeof(albumGid));
    album.string(2, "Album " + std::to_string(n));
    ProtoWriter image;
    uint8_t fileId[20];
    memset(fileId, n & 0xff, sizeof(fileId));
    image.bytes(1, fileId, sizeof(fileId));
    image.varint(2, 2);
    image.varint(3, 640 * 2);
    ProtoWriter group;
    group.message(1, image);
    // A 64 px one, which the thumb picks.
    ProtoWriter small;
    uint8_t smallId[20];
    memset(smallId, (n + 0x80) & 0xff, sizeof(smallId));
    small.bytes(1, smallId, sizeof(smallId));
    small.varint(2, 1);
    small.varint(3, 64 * 2);
    group.message(1, small);
    album.message(17, group);
    track.message(3, album);
    ProtoWriter artist;
    uint8_t artistGid[16];
    memset(artistGid, 0x40 + (n & 0x0f), sizeof(artistGid));
    artist.bytes(1, artistGid, sizeof(artistGid));
    artist.string(2, "Artist " + std::to_string(n));
    track.message(4, artist);
    track.varint(7, static_cast<uint64_t>(200000 + n * 1000) * 2);
    (void)uri;
    return track.data();
}

// apresolve, login5 and spclient.
class FakeSpotify : public HttpClient {
public:
    explicit FakeSpotify(FakeClock& clock)
        : m_clock(clock)
    {
    }

    // login5: Ok gives a token, Refused an invalid credential, Busy a 503, Challenge a hashcash first.
    enum class Login { Ok, Refused, Busy, Challenge };
    Login login { Login::Ok };
    uint32_t tokenSeconds { 3600 };
    std::string userName { "fakeuser" };
    std::vector<uint8_t> credential { 's', '3', 'c', 'r', '3', 't' };
    // The valid tokens. A PUT with any other gets a 401.
    std::set<std::string> validTokens;
    int tokensIssued { 0 };
    int putAnswer { 200 };
    std::string retryAfter;
    std::vector<FakeDevice> devices { { "phone-1", "Phone", 3 }, { "speaker-1", "Kitchen", 4 } };
    // context-resolve answers, by path.
    std::map<std::string, std::string> contexts;
    std::set<std::string> liked;
    std::vector<SeenPut> puts;
    std::vector<HttpClientRequest> requests;
    int metadataCalls { 0 };
    // Tracks whose metadata carries a gid and an original_video, by uri. An empty gid is a track with no video.
    std::map<std::string, std::vector<uint8_t>> videoGids;
    // What extended-metadata and collection/contains answer; 200 unless a test says otherwise.
    int metadataStatus { 200 };
    int containsStatus { 200 };
    int collectionWrites { 0 };
    // What connect-state answers a command the device sends itself, and the bodies it got.
    int commandAnswer { 404 };
    // What connect-state answers the move-playback transfer POST.
    int transferAnswer { 200 };
    std::vector<std::string> ownCommands;
    // Every PUT's body as it came.
    std::vector<std::string> putBodies;
    // What color-lyrics answers when it isn't 0. Like the service, it answers 400 to a request
    // without App-Platform.
    int lyricsAnswer { 0 };
    // Called with each GET's path before it is answered.
    std::function<void(const std::string&)> onGet;

    void expireTokens() { validTokens.clear(); }

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        requests.push_back(request);
        response = HttpClientResponse();
        const std::string& url = request.url;
        if (url.rfind("https://apresolve.spotify.com/", 0) == 0) {
            response.status = 200;
            response.body = "{\"accesspoint\":[\"ap.example:443\"],\"dealer\":[\"dealer.test:443\"],\"spclient\":[\"spclient.test:443\"]}";
            return true;
        }
        if (url == kLogin5Url)
            return answerLogin(request, response);
        std::string prefix = "https://spclient.test:443";
        if (url.rfind(prefix, 0) != 0) {
            response.error = "no such host";
            return false;
        }
        std::string path = url.substr(prefix.size());
        std::string auth = header(request, "Authorization");
        if (auth.rfind("Bearer ", 0) != 0 || !validTokens.count(auth.substr(7))) {
            response.status = 401;
            return true;
        }
        if (request.method == "PUT" && path.rfind("/connect-state/v1/devices/", 0) == 0) {
            puts.push_back(readPut(request.body, header(request, "X-Spotify-Connection-Id")));
            putBodies.push_back(request.body);
            response.status = putAnswer;
            if (putAnswer == 429 && !retryAfter.empty())
                response.headers.emplace_back("Retry-After", retryAfter);
            if (putAnswer == 200) {
                auto cluster = encodeFakeCluster(puts.back().active ? deviceId : activeId, m_clock.unixMs(), allDevices());
                response.body.assign(cluster.begin(), cluster.end());
            }
            return true;
        }
        if (request.method == "GET") {
            if (onGet)
                onGet(path);
            if (path.rfind("/color-lyrics/", 0) == 0 && (header(request, "App-Platform").empty() || lyricsAnswer)) {
                response.status = lyricsAnswer ? lyricsAnswer : 400;
                return true;
            }
            auto found = contexts.find(path);
            response.status = found == contexts.end() ? 404 : 200;
            if (found != contexts.end())
                response.body = found->second;
            return true;
        }
        if (request.method == "POST" && path.rfind("/connect-state/v1/player/command/from/", 0) == 0) {
            ownCommands.push_back(request.body);
            response.status = commandAnswer;
            return true;
        }
        if (request.method == "POST" && path.rfind("/connect-state/v1/connect/transfer/from/", 0) == 0) {
            response.status = transferAnswer;
            return true;
        }
        if (path == "/extended-metadata/v0/extended-metadata") {
            ++metadataCalls;
            response.status = metadataStatus;
            if (metadataStatus == 200)
                response.body = metadataAnswer(request.body);
            return true;
        }
        if (path == "/collection/v2/write") {
            ++collectionWrites;
            ProtoField item, uri;
            auto data = reinterpret_cast<const uint8_t*>(request.body.data());
            uint64_t removed = 0;
            if (protoFindBytes(data, request.body.size(), 3, item) && protoFindBytes(item.data, item.size, 1, uri)) {
                protoFindVarint(item.data, item.size, 3, removed);
                if (removed)
                    liked.erase(protoText(uri));
                else
                    liked.insert(protoText(uri));
            }
            response.status = 200;
            return true;
        }
        if (path == "/collection/v2/contains") {
            ProtoWriter answer;
            ProtoReader reader(reinterpret_cast<const uint8_t*>(request.body.data()), request.body.size());
            ProtoField field;
            while (reader.next(field)) {
                ProtoField uri;
                if (field.number == 3 && protoFindBytes(field.data, field.size, 1, uri))
                    answer.varint(1, liked.count(protoText(uri)));
            }
            response.status = containsStatus;
            if (containsStatus == 200)
                response.body.assign(answer.data().begin(), answer.data().end());
            return true;
        }
        response.status = 404;
        return true;
    }

    std::string deviceId;
    // Who the cluster says plays when this device doesn't.
    std::string activeId;

    std::vector<FakeDevice> allDevices() const
    {
        auto out = devices;
        if (!deviceId.empty())
            out.push_back({ deviceId, "Nintendo Wii U", 9 });
        return out;
    }

    int count(const std::string& pathPart) const
    {
        int n = 0;
        for (auto& request : requests)
            n += request.url.find(pathPart) != std::string::npos;
        return n;
    }

private:
    static std::string header(const HttpClientRequest& request, const char* name)
    {
        for (auto& entry : request.headers) {
            if (entry.first == name)
                return entry.second;
        }
        return { };
    }

    bool answerLogin(const HttpClientRequest& request, HttpClientResponse& response)
    {
        if (login == Login::Busy) {
            response.status = 503;
            return true;
        }
        auto data = reinterpret_cast<const uint8_t*>(request.body.data());
        ProtoField stored, user, secret, solutions;
        bool hasCredential = protoFindBytes(data, request.body.size(), 100, stored) && protoFindBytes(stored.data, stored.size, 1, user)
            && protoFindBytes(stored.data, stored.size, 2, secret);
        bool good = hasCredential && protoText(user) == userName && std::vector<uint8_t>(secret.data, secret.data + secret.size) == credential;
        ProtoWriter answer;
        if (!good || login == Login::Refused) {
            answer.varint(2, static_cast<uint32_t>(Login5Error::InvalidCredentials));
        } else if (login == Login::Challenge && !protoFindBytes(data, request.body.size(), 3, solutions)) {
            ProtoWriter hashcash;
            hashcash.bytes(1, std::vector<uint8_t> { 1, 2, 3, 4, 5, 6, 7, 8 });
            hashcash.varint(2, 10);
            ProtoWriter challenge;
            challenge.message(1, hashcash);
            ProtoWriter challenges;
            challenges.message(1, challenge);
            answer.message(3, challenges);
            answer.bytes(5, std::vector<uint8_t> { 'c', 't', 'x' });
        } else {
            std::string token = "tok-" + std::to_string(++tokensIssued);
            validTokens.insert(token);
            ProtoWriter ok;
            ok.string(1, userName);
            ok.string(2, token);
            ok.varint(4, tokenSeconds);
            answer.message(1, ok);
        }
        response.status = 200;
        response.body.assign(answer.data().begin(), answer.data().end());
        return true;
    }

    std::string metadataAnswer(const std::string& body)
    {
        ProtoWriter array;
        array.varint(2, kExtensionTrackV4);
        ProtoReader reader(reinterpret_cast<const uint8_t*>(body.data()), body.size());
        ProtoField field;
        while (reader.next(field)) {
            ProtoField uri;
            if (field.number != 2 || !protoFindBytes(field.data, field.size, 1, uri))
                continue;
            std::string text = protoText(uri);
            int n = atoi(text.c_str() + text.rfind(':') + 1);
            ProtoWriter header;
            header.varint(1, 200);
            ProtoWriter any;
            any.string(1, "type.googleapis.com/spotify.metadata.Track");
            ProtoWriter track;
            track.data() = encodeFakeTrack(text, n);
            auto video = videoGids.find(text);
            if (video != videoGids.end()) {
                uint8_t gid[16];
                gidFromUri(text, gid);
                track.bytes(1, gid, sizeof(gid));
                if (!video->second.empty()) {
                    ProtoWriter videoRef;
                    videoRef.bytes(1, video->second);
                    track.message(38, videoRef);
                }
            }
            any.bytes(2, track.data());
            ProtoWriter entry;
            entry.message(1, header);
            entry.string(2, text);
            entry.message(3, any);
            array.message(3, entry);
        }
        ProtoWriter out;
        out.message(2, array);
        return std::string(out.data().begin(), out.data().end());
    }

    FakeClock& m_clock;
};

} // namespace App
