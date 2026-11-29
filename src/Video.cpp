#include "Video.h"

#include "ConnectProto.h"
#include "Json.h"
#include "Protobuf.h"
#include "Shape.h"
#include "TrackFiles.h"

namespace App {

namespace {

constexpr size_t kCacheTracks = 16;
constexpr const char* kTrackPrefix = "spotify:track:";

} // namespace

VideoSource::VideoSource(Metadata metadata, Playable playable, std::function<void(const std::string&)> log, bool shape)
    : m_metadata(std::move(metadata))
    , m_playable(std::move(playable))
    , m_log(std::move(log))
    , m_shape(shape)
{
}

void VideoSource::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

// The structure of what a track's metadata says about its video, and what the metadata service
// answers for the video's gid taken as a track and as an episode. Nothing here prints a value, an
// id or a name.
void VideoSource::shapeVideos(const PlayableTrack& track)
{
    size_t index = 0;
    for (auto& message : track.videoMessages) {
        bool ok = false;
        auto lines = protoShape(message.data(), message.size(), ok);
        log("shape: original_video " + std::to_string(++index) + " of " + std::to_string(track.videoMessages.size()) + ": " + std::to_string(message.size())
            + " bytes" + (ok ? "" : ", not a message"));
        for (auto& line : lines)
            log("shape:   " + line);
    }
    if (!track.videos.empty()) {
        shapeGidAs("track", track.videos[0]);
        shapeGidAs("episode", track.videos[0]);
    }
}

void VideoSource::shapeGidAs(const char* kind, const std::vector<uint8_t>& gid)
{
    std::string uri = uriFromGid(kind, gid.data(), gid.size());
    if (uri.empty())
        return;
    ++m_shapeRequests;
    SpclientResult answer = m_metadata(uri);
    std::string head = std::string("shape: the video gid as a ") + kind + ": http " + std::to_string(answer.status) + ", " + std::to_string(answer.body.size()) + " bytes";
    const uint8_t* body = reinterpret_cast<const uint8_t*>(answer.body.data());
    ProtoReader reader(body, answer.body.size());
    ProtoField array;
    while (reader.next(array)) {
        if (array.number != 2 || array.wireType != 2)
            continue;
        uint64_t extension = 0;
        protoFindVarint(array.data, array.size, 2, extension);
        ProtoReader entries(array);
        ProtoField entry;
        while (entries.next(entry)) {
            if (entry.number != 3 || entry.wireType != 2)
                continue;
            uint64_t status = 0;
            ProtoField header;
            if (protoFindBytes(entry.data, entry.size, 1, header))
                protoFindVarint(header.data, header.size, 1, status);
            std::string type = "none";
            ProtoField any, typeUrl;
            if (protoFindBytes(entry.data, entry.size, 3, any) && protoFindBytes(any.data, any.size, 1, typeUrl))
                type = anyTypeName(protoText(typeUrl));
            head += ", extension " + std::to_string(extension < 64 ? extension : 0) + " entry status " + (status < 1000 ? std::to_string(status) : std::string("other"))
                + " type " + type;
        }
    }
    log(head);
    if (!answer.body.empty())
        logProtoShape(m_log, "the video gid as a " + std::string(kind), body, answer.body.size());
}

VideoSource::Result VideoSource::probe(const std::string& trackUri)
{
    Result result;
    if (trackUri.compare(0, 14, kTrackPrefix) != 0) {
        result.state = State::None;
        return result;
    }
    for (auto it = m_cache.begin(); it != m_cache.end(); ++it) {
        if (it->uri != trackUri)
            continue;
        Result hit = it->result;
        hit.cached = true;
        m_cache.splice(m_cache.begin(), m_cache, it);
        return hit;
    }
    ++m_requests;
    SpclientResult answer = m_metadata(trackUri);
    PlayableTrack track;
    if (!answer.ok() || !findPlayableTrack(reinterpret_cast<const uint8_t*>(answer.body.data()), answer.body.size(), trackUri, track)) {
        log("video: metadata answered " + std::to_string(answer.status) + ", " + std::to_string(answer.body.size()) + " bytes, no track in it");
        return result;
    }
    result.videos = track.videos.size();
    if (m_shape)
        shapeVideos(track);
    if (track.videos.empty())
        result.state = State::None;
    else if (m_playable && m_playable(track.videos[0], result.stream) && !result.stream.url.empty()) {
        result.state = State::Ready;
        log("video: " + std::to_string(result.videos) + " video(s), the first, " + hexString(track.videos[0].data(), track.videos[0].size()) + ", plays");
    } else {
        result.state = State::Marked;
        log("video: " + std::to_string(result.videos) + " video(s), the first, " + hexString(track.videos[0].data(), track.videos[0].size())
            + ", has no stream here");
    }
    m_cache.push_front({ trackUri, result });
    if (m_cache.size() > kCacheTracks)
        m_cache.pop_back();
    return result;
}

const char* videoStateName(VideoSource::State state)
{
    switch (state) {
    case VideoSource::State::None: return "none";
    case VideoSource::State::Marked: return "marked";
    case VideoSource::State::Ready: return "ready";
    case VideoSource::State::Error: return "error";
    }
    return "error";
}

std::string videoStateJSON(const std::string& trackUri, const char* state, bool fullscreen, bool autoOpen)
{
    std::string out = "{\"trackId\":";
    jsonAppendString(out, trackUri);
    out += ",\"state\":";
    jsonAppendString(out, state);
    out += fullscreen ? ",\"fullscreen\":true" : ",\"fullscreen\":false";
    out += autoOpen ? ",\"auto\":true}" : ",\"auto\":false}";
    return out;
}

std::string videoStreamJSON(const std::string& trackUri, const VideoStream& stream)
{
    std::string out = "{\"trackId\":";
    jsonAppendString(out, trackUri);
    out += ",\"url\":";
    jsonAppendString(out, stream.url);
    out += ",\"mime\":";
    jsonAppendString(out, stream.mime);
    out += "}";
    return out;
}

} // namespace App
