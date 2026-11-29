// Video: the track's original_video read from an invented metadata answer, and VideoSource's
// states, its cache and its playable check against a fake metadata call. Every id is made up.

#include "ConnectProto.h"
#include "Protobuf.h"
#include "TrackFiles.h"
#include "Video.h"
#include "check.h"

#include <map>
#include <string>
#include <vector>

using namespace App;

namespace {

const std::string kPlain = "spotify:track:0000000000000000000001";
const std::string kWithVideo = "spotify:track:0000000000000000000002";
const std::string kProtected = "spotify:track:0000000000000000000003";
const std::string kEpisode = "spotify:episode:0000000000000000000004";

std::vector<uint8_t> gidOf(const std::string& uri)
{
    uint8_t gid[16];
    gidFromUri(uri, gid);
    return std::vector<uint8_t>(gid, gid + 16);
}

// A TRACK_V4 answer for uri with the given video gids, a Track's original_video being field 38.
std::string answerFor(const std::string& uri, const std::vector<std::vector<uint8_t>>& videos, bool badVideo = false)
{
    ProtoWriter track;
    track.bytes(1, gidOf(uri));
    track.varint(7, 200000 * 2);
    for (auto& gid : videos) {
        ProtoWriter video;
        video.bytes(1, gid);
        track.message(38, video);
    }
    if (badVideo) {
        ProtoWriter video;
        video.bytes(1, std::vector<uint8_t>(5, 7));
        track.message(38, video);
    }
    ProtoWriter header;
    header.varint(1, 200);
    ProtoWriter entry;
    entry.message(1, header);
    entry.string(2, uri);
    ProtoWriter any;
    any.string(1, "type.googleapis.com/spotify.metadata.Track");
    any.message(2, track);
    entry.message(3, any);
    ProtoWriter array;
    array.varint(2, kExtensionTrackV4);
    array.message(3, entry);
    ProtoWriter out;
    out.message(2, array);
    return std::string(out.data().begin(), out.data().end());
}

void testParse()
{
    std::vector<uint8_t> a(16, 0xa1), b(16, 0xb2);
    std::string body = answerFor(kWithVideo, { a, b }, true);
    PlayableTrack track;
    check(findPlayableTrack(reinterpret_cast<const uint8_t*>(body.data()), body.size(), kWithVideo, track) && track.videos.size() == 2
            && track.videos[0] == a && track.videos[1] == b,
        "original_video: two gids read, one with a short gid skipped");
    body = answerFor(kPlain, { });
    check(findPlayableTrack(reinterpret_cast<const uint8_t*>(body.data()), body.size(), kPlain, track) && track.videos.empty(),
        "original_video: a track with none has none");
    std::vector<std::vector<uint8_t>> many(kMaxVideos + 4, a);
    body = answerFor(kWithVideo, many);
    check(findPlayableTrack(reinterpret_cast<const uint8_t*>(body.data()), body.size(), kWithVideo, track) && track.videos.size() == kMaxVideos,
        "original_video: capped");
}

struct Fake {
    std::map<std::string, std::string> bodies;
    int asked { 0 };
    int status { 200 };
    VideoSource::Metadata metadata()
    {
        return [this](const std::string& uri) {
            ++asked;
            SpclientResult result;
            result.status = status;
            auto found = bodies.find(uri);
            if (found != bodies.end())
                result.body = found->second;
            return result;
        };
    }
};

void testSource()
{
    Fake fake;
    std::vector<uint8_t> clear(16, 0xa1), locked(16, 0xc3);
    fake.bodies[kPlain] = answerFor(kPlain, { });
    fake.bodies[kWithVideo] = answerFor(kWithVideo, { clear });
    fake.bodies[kProtected] = answerFor(kProtected, { locked });
    std::vector<std::string> lines;
    auto log = [&lines](const std::string& line) { lines.push_back(line); };
    int checks = 0;
    VideoSource source(fake.metadata(), [&](const std::vector<uint8_t>& gid, VideoStream& stream) {
        ++checks;
        if (gid != clear)
            return false;
        stream.url = "http://127.0.0.1:1/invented.mp4";
        stream.mime = "video/mp4";
        return true;
    }, log);

    auto none = source.probe(kPlain);
    check(none.state == VideoSource::State::None && none.videos == 0 && !none.cached && checks == 0, "a track with no video is none and never asks the check");
    auto ready = source.probe(kWithVideo);
    check(ready.state == VideoSource::State::Ready && ready.videos == 1 && ready.stream.url == "http://127.0.0.1:1/invented.mp4" && ready.stream.mime == "video/mp4",
        "a track whose video the check plays is ready, with the stream");
    auto marked = source.probe(kProtected);
    check(marked.state == VideoSource::State::Marked && marked.videos == 1 && marked.stream.url.empty(), "a video the check refuses is marked, with no stream");
    int before = fake.asked;
    auto again = source.probe(kWithVideo);
    check(again.cached && again.state == VideoSource::State::Ready && fake.asked == before && source.cachedTracks() == 3, "a second ask comes from the cache");
    check(source.probe(kEpisode).state == VideoSource::State::None && fake.asked == before, "an episode is none without a request");

    fake.status = 500;
    auto error = source.probe("spotify:track:0000000000000000000009");
    check(error.state == VideoSource::State::Error && source.cachedTracks() == 3, "an error is not cached");
    fake.status = 200;

    VideoSource blind(fake.metadata(), VideoSource::Playable(), log);
    check(blind.probe(kWithVideo).state == VideoSource::State::Marked, "with no check a video is only marked, which is the app's case");
    bool logged = false;
    for (auto& line : lines)
        logged = logged || line.find("video: 1 video(s), the first, a1a1") != std::string::npos;
    check(logged, "the log names the marker and the first gid");

    std::string state = videoStateJSON(kWithVideo, videoStateName(VideoSource::State::Ready));
    std::string stream = videoStreamJSON(kWithVideo, ready.stream);
    check(state == "{\"trackId\":\"" + kWithVideo + "\",\"state\":\"ready\",\"fullscreen\":true,\"auto\":false}"
            && videoStateJSON(kWithVideo, "ready", false, true) == "{\"trackId\":\"" + kWithVideo + "\",\"state\":\"ready\",\"fullscreen\":false,\"auto\":true}"
            && stream == "{\"trackId\":\"" + kWithVideo + "\",\"url\":\"http://127.0.0.1:1/invented.mp4\",\"mime\":\"video/mp4\"}",
        "the events' JSON");
}

} // namespace

int main()
{
    testParse();
    testSource();
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
