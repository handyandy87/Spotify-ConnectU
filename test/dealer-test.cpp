// The dealer's pieces on the Mac: JSON, gzip, WebSocket frames, the dealer's envelope and the
// connect-state messages, each against good input, bad input and a fuzzer.

#include "ConnectProto.h"
#include "Dealer.h"
#include "FakeDealer.h"
#include "Gzip.h"
#include "Json.h"
#include "WebSocket.h"
#include "check.h"

using namespace App;

namespace {

uint64_t fuzzState = 0x2545f4914f6cdd1dull;
uint64_t nextRandom()
{
    fuzzState ^= fuzzState << 13;
    fuzzState ^= fuzzState >> 7;
    fuzzState ^= fuzzState << 17;
    return fuzzState;
}

std::vector<uint8_t> mutate(std::vector<uint8_t> bytes)
{
    if (bytes.empty())
        return bytes;
    int flips = 1 + nextRandom() % 4;
    for (int i = 0; i < flips; ++i)
        bytes[nextRandom() % bytes.size()] ^= static_cast<uint8_t>(1 + nextRandom() % 255);
    if (nextRandom() % 4 == 0)
        bytes.resize(nextRandom() % (bytes.size() + 1));
    return bytes;
}

void json()
{
    JsonValue value;
    check(parseJson("{\"a\":[1,2.5,-3e2,true,false,null],\"b\":\"x\\u00e9\\ud83d\\ude00\\n\",\"c\":{}}", value) && value["a"].items().size() == 6
            && value["a"].items()[2].number() == -300 && value["b"].string() == "x\xc3\xa9\xf0\x9f\x98\x80\n" && value["c"].isObject(),
        "JSON with every kind of value and escapes");
    check(parseJson("{\"n\":\"1234567890123\"}", value) && value["n"].integer() == 1234567890123ll, "a number in a string reads as an integer");
    check(parseJson("{\"n\":\"9999999999999999999\"}", value) && value["n"].integer(-5) == -5, "a 19-digit string falls back instead of overflowing");
    check(parseJson("{\"n\":\"-999999999999999999\"}", value) && value["n"].integer(-5) == -999999999999999999ll, "18 digits still read");
    for (auto bad : { "", "{", "{\"a\":}", "[1,]", "{\"a\":1}x", "\"\\ud800\"", "nul", "{\"a\" 1}", "01", "\"\x01\"" })
        check(!parseJson(bad, value), "bad JSON is refused", bad);
    std::string deep(40, '[');
    deep += std::string(40, ']');
    check(!parseJson(deep, value), "nesting past the limit is refused");
    JsonLimits small;
    small.maxBytes = 8;
    check(!parseJson("{\"a\":12345}", value, small), "text past maxBytes is refused");
    std::string out;
    jsonAppendString(out, "a\"b\\c\x01");
    check(out == "\"a\\\"b\\\\c\\u0001\"", "a string written back escaped", out);

    int parsed = 0;
    std::string seed = "{\"type\":\"request\",\"key\":\"k\",\"payload\":{\"compressed\":\"AAAA\"},\"headers\":{\"a\":\"b\"},\"n\":[1,2,{\"x\":null}]}";
    for (int i = 0; i < 20000; ++i) {
        auto bytes = mutate(std::vector<uint8_t>(seed.begin(), seed.end()));
        parsed += parseJson(std::string(bytes.begin(), bytes.end()), value);
    }
    check(true, "20000 broken JSON texts without a crash", std::to_string(parsed) + " parsed");
}

void gzip()
{
    const std::vector<uint8_t> vector { 0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0xab, 0x56, 0xca, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xb2, 0x52,
        0x4a, 0x49, 0x4d, 0xcc, 0x49, 0x2d, 0x52, 0xaa, 0x05, 0x00, 0xf2, 0x18, 0x9f, 0x37, 0x12, 0x00, 0x00, 0x00 };
    std::vector<uint8_t> out;
    check(gunzip(vector.data(), vector.size(), out) && std::string(out.begin(), out.end()) == "{\"hello\":\"dealer\"}", "a gzip from python3 inflates");
    auto truncated = vector;
    truncated.resize(20);
    check(!gunzip(truncated.data(), truncated.size(), out), "a cut-off gzip is refused");
    auto bad = vector;
    bad[30] ^= 0xff;
    check(!gunzip(bad.data(), bad.size(), out), "a gzip with a bad checksum is refused");
    auto bomb = gzipBytes(std::string(kMaxInflated + 1, 'a'));
    check(bomb.size() < 10000 && !gunzip(bomb.data(), bomb.size(), out) && out.size() <= kMaxInflated, "a gzip that inflates past the cap is refused");
    auto small = gzipBytes(std::string(1000, 'b'));
    check(!gunzip(small.data(), small.size(), out, 999) && gunzip(small.data(), small.size(), out, 1000), "the cap is exact");
    for (int i = 0; i < 5000; ++i) {
        auto bytes = mutate(vector);
        gunzip(bytes.data(), bytes.size(), out, 4096);
    }
    check(true, "5000 broken gzips without a crash");
}

void frames()
{
    WsFrame frame;
    size_t consumed = 0;
    auto text = serverFrame(WsOpcode::Text, "hi");
    check(parseWsFrame(text.data(), text.size(), 100, frame, consumed) == WsParse::Frame && consumed == 4 && frame.fin
            && frame.opcode == WsOpcode::Text && std::string(frame.payload.begin(), frame.payload.end()) == "hi",
        "a text frame");
    auto mid = serverFrame(WsOpcode::Binary, std::string(300, 'x'));
    check(parseWsFrame(mid.data(), 3, 1000, frame, consumed) == WsParse::NeedMore, "a frame cut short needs more");
    check(parseWsFrame(mid.data(), mid.size(), 1000, frame, consumed) == WsParse::Frame && frame.payload.size() == 300, "a 16-bit length");
    auto big = serverFrame(WsOpcode::Binary, std::string(70000, 'x'));
    check(parseWsFrame(big.data(), big.size(), 100000, frame, consumed) == WsParse::Frame && frame.payload.size() == 70000, "a 64-bit length");
    check(parseWsFrame(big.data(), big.size(), 1000, frame, consumed) == WsParse::Bad, "past the max is bad before the payload comes");
    auto masked = text;
    masked[1] |= 0x80;
    check(parseWsFrame(masked.data(), masked.size(), 100, frame, consumed) == WsParse::Bad, "a masked frame from the server is bad");
    auto rsv = text;
    rsv[0] |= 0x40;
    check(parseWsFrame(rsv.data(), rsv.size(), 100, frame, consumed) == WsParse::Bad, "RSV bits are bad");
    auto opcode = text;
    opcode[0] = 0x83;
    check(parseWsFrame(opcode.data(), opcode.size(), 100, frame, consumed) == WsParse::Bad, "an opcode that doesn't exist is bad");
    auto ping = serverFrame(WsOpcode::Ping, std::string(126, 'p'));
    check(parseWsFrame(ping.data(), ping.size(), 1000, frame, consumed) == WsParse::Bad, "a control frame over 125 bytes is bad");
    auto split = serverFrame(WsOpcode::Ping, "p", false);
    check(parseWsFrame(split.data(), split.size(), 1000, frame, consumed) == WsParse::Bad, "a fragmented control frame is bad");
    const uint8_t mask[4] = { 1, 2, 3, 4 };
    auto client = encodeWsFrame(WsOpcode::Text, reinterpret_cast<const uint8_t*>("abc"), 3, mask);
    check(client.size() == 9 && client[0] == 0x81 && client[1] == 0x83 && client[6] == ('a' ^ 1), "a client frame is masked");
    check(webSocketAccept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", "the accept key from RFC 6455");

    for (int i = 0; i < 20000; ++i) {
        auto bytes = mutate(nextRandom() % 2 ? mid : text);
        parseWsFrame(bytes.data(), bytes.size(), 1000, frame, consumed);
    }
    check(true, "20000 broken frames without a crash");
}

void envelopes()
{
    DealerEnvelope envelope;
    std::string error;
    auto packed = gzipBytes("{\"x\":1}");
    std::string frame = "{\"type\":\"message\",\"uri\":\"hm://a\",\"headers\":{\"Transfer-Encoding\":\"gzip\"},\"payloads\":[\"" + base64Encode(packed.data(), packed.size()) + "\"]}";
    check(parseDealerEnvelope(frame, envelope, error) && envelope.type == DealerEnvelope::Type::Message && envelope.uri == "hm://a"
            && std::string(envelope.payload.begin(), envelope.payload.end()) == "{\"x\":1}" && envelope.header("transfer-encoding") == "gzip",
        "a gzip message", error);
    check(parseDealerEnvelope("{\"type\":\"message\",\"uri\":\"hm://a\",\"payloads\":[[104,105]]}", envelope, error)
            && std::string(envelope.payload.begin(), envelope.payload.end()) == "hi",
        "a payload as an array of bytes");
    check(parseDealerEnvelope("{\"type\":\"request\",\"key\":\"k\",\"message_ident\":\"hm://c\",\"payload\":{\"message_id\":3}}", envelope, error)
            && envelope.type == DealerEnvelope::Type::Request && envelope.key == "k" && envelope.uri == "hm://c" && envelope.payload.empty(),
        "a request with its payload inline, which the dealer reads from the text");
    check(parseDealerEnvelope("{\"type\":\"pong\"}", envelope, error) && envelope.type == DealerEnvelope::Type::Pong, "a pong");
    check(!parseDealerEnvelope("{\"type\":\"message\",\"payloads\":[\"AA\",\"AA\"]}", envelope, error), "two payloads are refused");
    check(!parseDealerEnvelope("{\"type\":\"message\",\"payloads\":[\"!!\"]}", envelope, error), "bad base64 is refused");
    check(!parseDealerEnvelope("{\"type\":\"message\",\"headers\":{\"Transfer-Encoding\":\"gzip\"},\"payloads\":[\"AAAA\"]}", envelope, error), "bad gzip is refused");
    check(!parseDealerEnvelope("[]", envelope, error) && !parseDealerEnvelope("{\"uri\":\"x\"}", envelope, error), "no object or no type is refused");
    int parsed = 0;
    for (int i = 0; i < 20000; ++i) {
        auto bytes = mutate(std::vector<uint8_t>(frame.begin(), frame.end()));
        parsed += parseDealerEnvelope(std::string(bytes.begin(), bytes.end()), envelope, error);
    }
    check(true, "20000 broken envelopes without a crash", std::to_string(parsed) + " parsed");
}

void protos()
{
    auto cluster = encodeFakeCluster("phone", 1234, { { "phone", "Phone", 3 }, { "tv", "TV", 5 } });
    Cluster read;
    check(parseCluster(cluster.data(), cluster.size(), read) && read.activeDeviceId == "phone" && read.playerTimestamp == 1234 && read.devices.size() == 2
            && read.devices[1].name == "TV" && read.devices[1].type == 5,
        "a cluster");
    std::vector<uint8_t> huge;
    for (int i = 0; i < 100; ++i) {
        auto one = encodeFakeCluster("", 1, { { "d" + std::to_string(i), "x", 1 } });
        huge.insert(huge.end(), one.begin(), one.end());
    }
    check(parseCluster(huge.data(), huge.size(), read) && read.devices.size() == kMaxClusterDevices, "a cluster's device list is capped");

    PlayerState state;
    state.active = true;
    state.track.uri = fakeTrackUri(1);
    state.playing = true;
    state.paused = true;
    state.positionMs = 5000;
    state.nextTracks = { { fakeTrackUri(2), "", "context" } };
    DeviceDescription device { "Nintendo Wii U", "id", "client", "1.0", true };
    PutStateFields fields;
    fields.reason = PutReason::PlayerStateChanged;
    fields.lastCommandDevice = "phone";
    fields.lastCommandId = 7;
    auto put = encodePutStateRequest(device, state, fields);
    auto seen = readPut(std::string(put.begin(), put.end()), "c");
    check(seen.reason == 4 && seen.active && seen.lastCommandId == 7 && seen.trackUri == fakeTrackUri(1) && seen.playing && seen.paused
            && seen.positionMs == 5000 && seen.nextTracks == 1 && seen.disableVolume && seen.volume == kFixedVolume,
        "a PUT round trip");

    std::vector<TrackInfo> tracks;
    ProtoWriter any;
    any.bytes(2, encodeFakeTrack(fakeTrackUri(3), 3));
    ProtoWriter header;
    header.varint(1, 200);
    ProtoWriter entry;
    entry.message(1, header);
    entry.string(2, fakeTrackUri(3));
    entry.message(3, any);
    ProtoWriter array;
    array.varint(2, kExtensionTrackV4);
    array.message(3, entry);
    ProtoWriter response;
    response.message(2, array);
    check(parseExtendedMetadataResponse(response.data().data(), response.data().size(), tracks) && tracks.size() == 1 && tracks[0].name == "Song 3"
            && tracks[0].durationMs == 203000 && tracks[0].uri == fakeTrackUri(3),
        "extended metadata");
    uint8_t albumGid[16], artistGid[16];
    memset(albumGid, 0x23, sizeof(albumGid));
    memset(artistGid, 0x43, sizeof(artistGid));
    check(!tracks.empty() && tracks[0].albumUri == uriFromGid("album", albumGid, 16) && tracks[0].artistUri == uriFromGid("artist", artistGid, 16)
            && tracks[0].albumUri.compare(0, 14, "spotify:album:") == 0 && tracks[0].artistUri.compare(0, 15, "spotify:artist:") == 0,
        "extended metadata carries the album and first artist uris");
    uint8_t gid[16] = { };
    check(trackUriFromGid(gid, 16) == "spotify:track:0000000000000000000000" && isSpotifyUri(fakeTrackUri(1), "track")
            && !isSpotifyUri("spotify:track:short", "track") && !isSpotifyUri(fakeTrackUri(1), "album"),
        "track uris");

    std::vector<std::vector<uint8_t>> seeds = { cluster, put, response.data() };
    for (int i = 0; i < 30000; ++i) {
        auto bytes = mutate(seeds[i % 3]);
        Cluster c;
        ClusterUpdate u;
        TransferState t;
        parseCluster(bytes.data(), bytes.size(), c);
        parseClusterUpdate(bytes.data(), bytes.size(), u);
        parseTransferState(bytes.data(), bytes.size(), t);
        parseExtendedMetadataResponse(bytes.data(), bytes.size(), tracks);
        std::vector<bool> found;
        parseCollectionContains(bytes.data(), bytes.size(), found);
    }
    check(true, "30000 broken protobufs through every reader without a crash");
}

} // namespace

int main()
{
    json();
    gzip();
    frames();
    envelopes();
    protos();
    printf("%s\n", failures ? "some failed" : "all passed");
    return failures ? 1 : 0;
}
