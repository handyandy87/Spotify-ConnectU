// The video probes: the shape printer, the map key names, the announced types and VideoSource's
// shape asks. Every id, name and secret here is made up, and what a test plants must never come back
// out of a probe.

#include "ConnectProto.h"
#include "Protobuf.h"
#include "Shape.h"
#include "TrackFiles.h"
#include "Video.h"
#include "check.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace App;

namespace {

const std::string kSecret = "FAKE-BEARER-TOKEN-0123456789";
const std::string kWithVideo = "spotify:track:0000000000000000000002";

// What encodePutStateRequest wrote before the switches existed, for the inputs putBytes uses below.
const std::string kGoldenGzip =
    "12fe010a9801080110ffff031a0e4e696e74656e646f205769692055223f10012801380140404a0b617564696f2f7472"
    "61636b4a0d617564696f2f657069736f6465500168017801800101980101a00101b00101b80101c80101900201320474"
    "65737438094a05332e322e36522830313233343536373839616263646566303132333435363738396162636465663031"
    "3233343536376a06636c69656e7412610880d095ffbc313204080010003a330a2473706f746966793a747261636b3a30"
    "303030303030303030303030303030303030303031120275303207636f6e7465787449000000000000f03f50e80758c0"
    "9a0c600168007000820106080010001800180220012804580560fbd095ffbc31";

const std::string kGoldenPlain =
    "12fb010a9501080110ffff031a0e4e696e74656e646f205769692055223c10012801380140404a0b617564696f2f7472"
    "61636b4a0d617564696f2f657069736f6465500168017801800101980101a00101b00101c80101900201320474657374"
    "38094a05332e322e36522830313233343536373839616263646566303132333435363738396162636465663031323334"
    "3536376a06636c69656e7412610880d095ffbc313204080010003a330a2473706f746966793a747261636b3a30303030"
    "303030303030303030303030303030303031120275303207636f6e7465787449000000000000f03f50e80758c09a0c60"
    "0168007000820106080010001800180220012804580560fbd095ffbc31";

std::string hexOf(const std::vector<uint8_t>& bytes)
{
    return hexString(bytes.data(), bytes.size());
}

std::string joined(const std::vector<std::string>& lines)
{
    std::string out;
    for (auto& line : lines)
        out += line + "\n";
    return out;
}

bool has(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

ProtoWriter entry(const std::string& key, const std::string& value)
{
    ProtoWriter out;
    out.string(1, key);
    out.string(2, value);
    return out;
}

void testShape()
{
    ProtoWriter inner;
    inner.string(1, "user-name-fake");
    inner.varint(2, 5);
    ProtoWriter message;
    message.string(1, kSecret);
    message.varint(2, 7);
    message.varint(3, 123456789);
    message.bytes(4, std::vector<uint8_t>(16, 0xde));
    message.message(5, inner);
    message.fixed64(6, 0x1122334455667788ULL);
    message.string(7, "spotify:track:0000000000000000000001");
    message.string(7, "spotify:track:0000000000000000000002");
    message.string(7, "spotify:track:0000000000000000000003");
    bool ok = false;
    auto lines = protoShape(message.data().data(), message.data().size(), ok);
    std::string text = joined(lines);
    check(ok && has(text, "f1 string(28)") && has(text, "f2 varint=7") && has(text, "f4 bytes(16)") && has(text, "f6 fixed64"), "shape: field numbers, wire types and lengths", text);
    check(has(text, "f3 varint\n") && !has(text, "123456789") && !has(text, "f3 varint="), "shape: a varint of 64 or more shows no value");
    check(has(text, "f5 msg(") && has(text, "  f1 string(14)") && has(text, "  f2 varint=5"), "shape: a nested message is shown nested");
    check(has(text, "f7 string(36) x3"), "shape: a run of the same shape folds", text);
    check(!has(text, "FAKE") && !has(text, "BEARER") && !has(text, "user-name") && !has(text, "spotify") && !has(text, "1122") && !has(text, "dede") && !has(text, "0000000"),
        "shape: no planted string, id or byte value comes out", text);

    uint8_t garbage[] = { 0x0a, 0x7f, 0x01 };
    protoShape(garbage, sizeof(garbage), ok);
    check(!ok, "shape: bytes that aren't a message give none");

    std::vector<std::string> logged;
    logProtoShape([&logged](const std::string& line) { logged.push_back(line); }, "a title", message.data().data(), message.data().size());
    bool allShape = std::all_of(logged.begin(), logged.end(), [](const std::string& line) { return line.rfind("shape: ", 0) == 0; });
    check(logged.size() > 2 && logged[0].rfind("shape: a title: ", 0) == 0 && allShape && !has(joined(logged), "FAKE"), "shape: every printed line starts with shape:");

    ProtoWriter wide;
    for (uint32_t i = 1; i <= kMaxShapeLines + 40; ++i)
        wide.varint(i, i % 2);
    logged.clear();
    logProtoShape([&logged](const std::string& line) { logged.push_back(line); }, "wide", wide.data().data(), wide.data().size());
    check(logged.size() == kMaxShapeLines + 2 && has(logged.back(), "more lines cut"), "shape: the lines are capped", std::to_string(logged.size()));

    check(anyTypeName("type.googleapis.com/spotify.metadata.Track") == "spotify.metadata.Track" && anyTypeName("type.googleapis.com/other.Thing") == "<other>"
            && anyTypeName("type.googleapis.com/spotify.bad name") == "<other>" && anyTypeName("https://x/" + kSecret) == "<other>",
        "an Any's type name is kept only for spotify.<name>");
}

void testKeys()
{
    check(plainKeyName("media.type") && plainKeyName("is_explicit") && plainKeyName("album-title") && plainKeyName("title"), "key names: plain ones pass");
    check(!plainKeyName("") && !plainKeyName("x") && !plainKeyName("9lives") && !plainKeyName("spotify:track:abc") && !plainKeyName("has space")
            && !plainKeyName("xYz0123456789ABCDEFGHIJ") && !plainKeyName("deadbeef_deadbeefdeadbeefdeadbeef-and-then-some-more-long-text") && !plainKeyName("a1b2c3d4e5f60718"),
        "key names: ids, hex runs, spaces, colons and long strings don't");

    ProtoWriter track;
    track.string(1, "spotify:track:0000000000000000000002");
    track.string(2, "uid-fake");
    track.message(3, entry("media.type", kSecret));
    track.message(3, entry("is_explicit", "false"));
    track.message(3, entry("xYz0123456789ABCDEFGHIJ", "v"));
    track.message(3, entry("spotify:track:0000000000000000000009", "uid"));
    track.varint(4, 99);
    ProtoWriter nested;
    nested.message(3, entry("deep.key", "v"));
    track.message(9, nested);
    auto keys = protoMapKeys(track.data().data(), track.data().size());
    check(keys.names == std::vector<std::string>({ "media.type", "is_explicit", "deep.key" }) && keys.other == 2, "key names: the map entries, one level in too, ids not printed",
        std::to_string(keys.names.size()) + "/" + std::to_string(keys.other));

    JsonValue metadata;
    parseJson("{\"media.type\":\"" + kSecret + "\",\"title\":\"x\",\"0123456789abcdef0123456789abcdef\":\"y\"}", metadata);
    auto jsonKeys = jsonMapKeys(metadata);
    check(jsonKeys.names == std::vector<std::string>({ "media.type", "title" }) && jsonKeys.other == 1, "key names: a JSON object's keys");

    std::vector<std::string> logs;
    ShapeProbe probe(true, false, [&logs](const std::string& line) { logs.push_back(line); });
    probe.trackKeys("first place", track.data().data(), track.data().size());
    size_t after = logs.size();
    std::string text = joined(logs);
    check(has(text, "shape: map key media.type (first place)") && has(text, "shape: map key is_explicit") && has(text, "3 map keys, 3 new, 2 not printed, 3 distinct so far")
            && !has(text, "FAKE") && !has(text, "false") && !has(text, "xYz0123") && !has(text, "spotify"),
        "key log: a line per new name and the count, no value", text);
    probe.trackKeys("first place", track.data().data(), track.data().size());
    probe.trackKeys("second place", track.data().data(), track.data().size());
    check(logs.size() == after + 1 && has(logs.back(), "second place: 3 map keys, 0 new") && probe.distinctKeys() == 3, "key log: a name is printed once per session");

    ProtoWriter other;
    other.message(3, entry("media.type", "v"));
    other.message(3, entry("added.later", "v"));
    probe.trackKeys("second place", other.data().data(), other.data().size());
    check(has(logs.back(), "2 map keys, 1 new") && has(logs[logs.size() - 2], "map key added.later (second place)") && probe.distinctKeys() == 4, "key log: a new name later is printed alone");

    std::vector<std::string> quiet;
    ShapeProbe off(false, false, [&quiet](const std::string& line) { quiet.push_back(line); });
    off.trackKeys("x", track.data().data(), track.data().size());
    off.jsonTrackKeys("x", "", metadata);
    off.transferred(track.data().data(), track.data().size());
    off.playerState(track.data().data(), track.data().size());
    check(quiet.empty(), "key log: with both switches off nothing is printed");

    logs.clear();
    ShapeProbe jsonProbe(true, false, [&logs](const std::string& line) { logs.push_back(line); });
    jsonProbe.jsonTrackKeys("json", "", metadata);
    check(has(joined(logs), "map key title (json)") && !has(joined(logs), "FAKE"), "key log: a JSON track's keys, no value");
}

void testStateShape()
{
    ProtoWriter playback;
    playback.varint(1, 1700000000000ULL);
    playback.message(5, entry("uri-ish", kSecret));
    std::vector<std::string> logs;
    ShapeProbe withoutTypes(true, false, [&logs](const std::string& line) { logs.push_back(line); });
    withoutTypes.transferred(playback.data().data(), playback.data().size());
    withoutTypes.playerState(playback.data().data(), playback.data().size());
    check(logs.empty(), "state shape: off without CONNECT_VIDEO_TYPES");

    ShapeProbe probe(false, true, [&logs](const std::string& line) { logs.push_back(line); });
    probe.playerState(playback.data().data(), playback.data().size());
    check(logs.empty(), "state shape: a player state before any transfer is not printed");
    probe.transferred(playback.data().data(), playback.data().size());
    probe.playerState(playback.data().data(), playback.data().size());
    probe.playerState(playback.data().data(), playback.data().size());
    std::string text = joined(logs);
    check(has(text, "shape: transfer playback: ") && has(text, "shape: first player state after the transfer: ") && !has(text, "FAKE") && !has(text, "BEARER"),
        "state shape: the transfer's playback and the first state after it, no value", text);
    check(std::count_if(logs.begin(), logs.end(), [](const std::string& line) { return has(line, "first player state after"); }) == 1, "state shape: the state only once per transfer");
}

DeviceDescription device(bool gzip, bool types)
{
    DeviceDescription out;
    out.name = "Nintendo Wii U";
    out.deviceId = "0123456789abcdef0123456789abcdef01234567";
    out.clientId = "client";
    out.softwareVersion = "test";
    out.gzipPushes = gzip;
    out.videoTypes = types;
    return out;
}

std::vector<uint8_t> putBytes(const DeviceDescription& description)
{
    PlayerState state;
    state.active = true;
    state.track.uri = "spotify:track:0000000000000000000001";
    state.track.uid = "u0";
    state.playing = true;
    state.durationMs = 200000;
    state.positionMs = 1000;
    state.positionAt = 1700000000000ULL;
    PutStateFields fields;
    fields.reason = PutReason::PlayerStateChanged;
    fields.clientTimestamp = 1700000000123ULL;
    fields.hasBeenPlayingForMs = 5;
    return encodePutStateRequest(description, state, fields);
}

std::vector<uint8_t> capabilitiesOf(const std::vector<uint8_t>& put)
{
    ProtoField caps;
    if (!protoFindPath(put.data(), put.size(), { 2, 1, 4 }, caps))
        return { };
    return std::vector<uint8_t>(caps.data, caps.data + caps.size);
}

void testAnnounce()
{
    check(hexOf(putBytes(device(true, false))) == kGoldenGzip, "announce: the default PUT is byte for byte what it was");
    check(hexOf(putBytes(device(false, false))) == kGoldenPlain, "announce: the same with gzip pushes off");
    check(!has(kGoldenGzip, "766964656f"), "announce: the golden has no video string");

    auto plain = capabilitiesOf(putBytes(device(true, false)));
    auto types = capabilitiesOf(putBytes(device(true, true)));
    ProtoWriter episode, track;
    episode.string(9, "video/episode");
    track.string(9, "video/track");
    std::vector<uint8_t> both = episode.data();
    both.insert(both.end(), track.data().begin(), track.data().end());
    check(!plain.empty() && types.size() == plain.size() + both.size(), "announce: the types add the two strings and nothing else in size");
    auto at = std::search(types.begin(), types.end(), both.begin(), both.end());
    std::vector<uint8_t> without = types;
    if (at != types.end())
        without.erase(without.begin() + (at - types.begin()), without.begin() + (at - types.begin()) + both.size());
    check(at != types.end() && without == plain, "announce: taking the two field 9 strings out of the types-on bytes gives the default ones");
    ProtoWriter episodeAudio;
    episodeAudio.string(9, "audio/episode");
    auto audio = std::search(types.begin(), types.end(), episodeAudio.data().begin(), episodeAudio.data().end());
    check(audio != types.end() && audio + episodeAudio.data().size() == at, "announce: the video strings follow audio/episode");
    check(!DeviceDescription().videoTypes, "announce: the types are off unless the description asks");
}

std::string gidUri(const char* kind, const std::vector<uint8_t>& gid)
{
    return uriFromGid(kind, gid.data(), gid.size());
}

// A metadata answer for uri with one entry of the given status, holding the Track if there is one.
std::string answer(const std::string& uri, uint32_t extension, uint64_t status, const ProtoWriter* track)
{
    ProtoWriter header;
    header.varint(1, status);
    ProtoWriter item;
    item.message(1, header);
    item.string(2, uri);
    if (track) {
        ProtoWriter any;
        any.string(1, "type.googleapis.com/spotify.metadata.Track");
        any.message(2, *track);
        item.message(3, any);
    }
    ProtoWriter array;
    array.varint(2, extension);
    array.message(3, item);
    ProtoWriter out;
    out.message(2, array);
    return std::string(out.data().begin(), out.data().end());
}

void testVideoSource()
{
    std::vector<uint8_t> gid(16, 0xa1);
    std::string trackUri = gidUri("track", gid), episodeUri = gidUri("episode", gid);
    std::map<std::string, std::string> bodies;
    int asked = 0;
    std::vector<std::string> asks;
    VideoSource::Metadata metadata = [&](const std::string& uri) {
        ++asked;
        asks.push_back(uri);
        SpclientResult result;
        result.status = 200;
        result.body = bodies[uri];
        return result;
    };

    uint8_t played[16];
    gidFromUri(kWithVideo, played);
    ProtoWriter video;
    video.bytes(1, gid);
    video.string(2, "FAKE-EXTRA-NAME");
    video.varint(3, 999999);
    ProtoWriter odd;
    odd.bytes(1, std::vector<uint8_t>(5, 7));
    ProtoWriter marked;
    marked.bytes(1, played, 16);
    marked.message(38, video);
    marked.message(38, odd);
    bodies[kWithVideo] = answer(kWithVideo, kExtensionTrackV4, 200, &marked);
    ProtoWriter episodeHit;
    episodeHit.bytes(1, gid);
    episodeHit.string(2, "FAKE-EPISODE-TITLE");
    bodies[trackUri] = answer(trackUri, kExtensionTrackV4, 404, nullptr);
    bodies[episodeUri] = answer(episodeUri, kExtensionEpisodeV4Kind, 200, &episodeHit);

    std::vector<std::string> lines;
    auto log = [&lines](const std::string& line) { lines.push_back(line); };
    VideoSource shaped(metadata, VideoSource::Playable(), log, true);
    auto result = shaped.probe(kWithVideo);
    std::string text;
    for (auto& line : lines)
        if (line.rfind("shape:", 0) == 0)
            text += line + "\n";
    check(result.state == VideoSource::State::Marked && result.videos == 1 && asked == 3 && shaped.shapeRequests() == 2 && shaped.requests() == 1,
        "video shape: the played track once and the video gid twice", std::to_string(asked));
    check(asks.size() == 3 && asks[1] == trackUri && asks[2] == episodeUri, "video shape: the gid asked as a track, then as an episode");
    check(has(text, "original_video 1 of 2: ") && has(text, "original_video 2 of 2: ") && has(text, "f2 string(15)") && has(text, "f3 varint\n") && has(text, "f1 bytes(16)"),
        "video shape: every field of the marker message, the dropped ones too", text);
    check(has(text, "the video gid as a track: http 200, ") && has(text, "extension 10 entry status 404 type none") && has(text, "as a episode: http 200")
            && has(text, "extension 12 entry status 200 type spotify.metadata.Track"),
        "video shape: the answers' statuses and type names", text);
    std::string tail = trackUri.substr(trackUri.rfind(':') + 1), played62 = kWithVideo.substr(kWithVideo.rfind(':') + 1);
    check(!has(text, "FAKE") && !has(text, "a1a1") && !has(text, tail) && !has(text, played62) && !has(text, "spotify:track") && !has(text, "999999"),
        "video shape: no value, id or name in any shape line", text);
    int before = asked;
    auto again = shaped.probe(kWithVideo);
    check(again.cached && asked == before && shaped.shapeRequests() == 2, "video shape: a cached track asks nothing more");

    asked = 0;
    lines.clear();
    VideoSource plain(metadata, VideoSource::Playable(), log);
    plain.probe(kWithVideo);
    bool anyShape = std::any_of(lines.begin(), lines.end(), [](const std::string& line) { return line.rfind("shape:", 0) == 0; });
    check(asked == 1 && plain.shapeRequests() == 0 && !anyShape, "video shape: off, the one ask and no shape line");

    asked = 0;
    ProtoWriter none;
    none.bytes(1, played, 16);
    bodies[kWithVideo] = answer(kWithVideo, kExtensionTrackV4, 200, &none);
    VideoSource noVideo(metadata, VideoSource::Playable(), log, true);
    noVideo.probe(kWithVideo);
    check(asked == 1 && noVideo.shapeRequests() == 0, "video shape: a track with no video makes no extra ask");
}

} // namespace

// The per-track video flags: the video id as its length and first four characters, the rendering
// flag as a short value, and nothing else of the track.
void testFlags()
{
    const std::string uri = "spotify:track:0000000000000000000002";
    ProtoWriter track;
    track.string(1, uri);
    track.message(3, entry("associated_video_id", "AbC1-secret-tail-9999"));
    track.message(3, entry("video_rendering_enabled", "false"));
    track.message(3, entry("title", kSecret));
    std::string seenUri;
    auto flags = protoTrackFlags(track.data().data(), track.data().size(), seenUri);
    auto line = trackFlagsLine(3, flags, "present");
    check(seenUri == uri && flags.hasVideoId && flags.videoIdLength == 21 && flags.videoIdHead == "AbC1" && flags.rendering == "false",
        "track flags: the id's length and head, the rendering value", flags.videoIdHead);
    check(line == "shape: track 3: associated_video_id present, length 21, first 4 chars AbC1; video_rendering_enabled false; field 38 present; from no message",
        "track flags: the line", line);
    check(!has(line, "secret") && !has(line, "FAKE") && !has(line, "spotify"), "track flags: nothing else of the track is in it");

    ProtoWriter nested;
    nested.message(3, entry("video_rendering_enabled", "maybe-" + kSecret));
    ProtoWriter outer;
    outer.string(1, uri);
    outer.message(9, nested);
    auto deep = protoTrackFlags(outer.data().data(), outer.data().size(), seenUri);
    check(!deep.hasVideoId && deep.hasRendering && deep.rendering == "other", "track flags: one level in too, an odd value is just other");

    ProtoWriter bare;
    bare.string(1, uri);
    auto none = protoTrackFlags(bare.data().data(), bare.data().size(), seenUri);
    none.known = true;
    none.where = "somewhere";
    check(trackFlagsLine(1, none, "absent") == "shape: track 1: associated_video_id absent, length 0, first 4 chars none; video_rendering_enabled absent; field 38 absent; from somewhere",
        "track flags: a track with neither key says absent for both", trackFlagsLine(1, none, "absent"));

    JsonValue metadata;
    parseJson("{\"associated_video_id\":\"%$#!abcdefg\",\"video_rendering_enabled\":\"1\",\"title\":\"x\"}", metadata);
    auto fromJson = jsonTrackFlags(metadata);
    check(fromJson.hasVideoId && fromJson.videoIdLength == 11 && fromJson.videoIdHead == "????" && fromJson.rendering == "1",
        "track flags: a JSON track's, an odd character in the head is a question mark", fromJson.videoIdHead);

    std::vector<std::string> logs;
    ShapeProbe probe(true, false, [&logs](const std::string& line) { logs.push_back(line); });
    probe.trackKeys("cluster", track.data().data(), track.data().size());
    check(probe.flagsFor(uri).known && probe.flagsFor(uri).where == "cluster" && !probe.flagsFor("spotify:track:other").known, "track flags: the probe remembers them by uri");
    probe.jsonTrackKeys("play command track", uri, metadata);
    check(probe.flagsFor(uri).where == "play command track" && probe.flagsFor(uri).rendering == "1", "track flags: the newest message wins");
    probe.jsonTrackKeys("play command context track", "", metadata);
    for (int i = 0; i < 12; ++i)
        probe.jsonTrackKeys("play", "spotify:track:n" + std::to_string(i), metadata);
    check(!probe.flagsFor(uri).known && probe.flagsFor("spotify:track:n11").known, "track flags: only the last few are kept");
    std::vector<std::string> quiet;
    ShapeProbe off(false, false, [&quiet](const std::string& l) { quiet.push_back(l); });
    off.trackKeys("cluster", track.data().data(), track.data().size());
    check(!off.flagsFor(uri).known && quiet.empty(), "track flags: with the switch off nothing is kept");
}

int main()
{
    testFlags();
    testShape();
    testKeys();
    testStateShape();
    testAnnounce();
    testVideoSource();
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
