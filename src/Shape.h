// What the video probes print: the structure of a protobuf message and the key names of its string
// maps, never a value. A shape line is a field number, a wire type and a length; a varint shows its
// value only under 64. A length-delimited field that parses as a message is shown nested, printable
// text is string(n) and anything else is bytes(n). Runs of fields with the same shape fold into one
// line with xN. A key name is printed only when it looks like a plain identifier.
#pragma once

#include "Json.h"
#include "Protobuf.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace App {

constexpr size_t kMaxShapeLines = 160;
// Tracks whose flags a probe remembers.
constexpr size_t kRememberedTracks = 8;

// Empty and ok false when the bytes aren't a message.
std::vector<std::string> protoShape(const uint8_t* data, size_t size, bool& ok);

// "spotify.metadata.Track" from an Any's type url when it is type.googleapis.com/spotify.<name>,
// "<other>" otherwise.
std::string anyTypeName(const std::string& typeUrl);

// The length-delimited field at the end of a path of nested message field numbers, the first
// match at each step.
bool protoFindPath(const uint8_t* data, size_t size, std::initializer_list<uint32_t> path, ProtoField& out);

// Calls log with a "shape:" line for title and one for each line of the message's shape, at most
// kMaxShapeLines of them.
void logProtoShape(const std::function<void(const std::string&)>& log, const std::string& title, const uint8_t* data, size_t size);

// A key worth printing: 2 to 48 letters, digits, '_', '.' or '-', starting with a letter. A name
// with none of '_', '.' or '-' and 20 or more characters is an id, and a hex run of 16 or more is
// one too, so neither is printed.
bool plainKeyName(const std::string&);

struct MapKeys {
    std::vector<std::string> names;
    // Keys that were skipped because they don't look like a name.
    size_t other { 0 };
};
// The keys of the string maps in a message, found by shape: a nested message whose only fields are
// 1 and 2, both text. Looks two levels down. The values are never read out.
MapKeys protoMapKeys(const uint8_t* data, size_t size);
// The keys of a JSON object.
MapKeys jsonMapKeys(const JsonValue& object);

// The two video flags a track message's metadata map can carry. The video id leaves the struct as
// its length and first four characters (a catalog id), the other flag as a short value; nothing else
// of the track does.
struct TrackFlags {
    // A message the probe saw named this track.
    bool known { false };
    bool hasVideoId { false };
    size_t videoIdLength { 0 };
    std::string videoIdHead;
    bool hasRendering { false };
    std::string rendering;
    // The message the flags came from.
    std::string where;
};
// The flags in a protobuf track message (the map entries, one level in too); uri gets the track's
// own uri from field 1.
TrackFlags protoTrackFlags(const uint8_t* data, size_t size, std::string& uri);
TrackFlags jsonTrackFlags(const JsonValue& metadata);
// "shape: track <n>: associated_video_id present, length 22, first 4 chars abcd; video_rendering_enabled true; field 38 absent"
// for the flags (absent when nothing named the track) and field38 (present, absent, unknown or not asked).
std::string trackFlagsLine(size_t n, const TrackFlags&, const char* field38);

// The probe's one log: key names once per session, and shapes capped in length.
class ShapeProbe {
public:
    // keys is CONNECT_VIDEO_SHAPE, state is CONNECT_VIDEO_TYPES.
    ShapeProbe(bool keys, bool state, std::function<void(const std::string&)> log);

    bool keysOn() const { return m_keys; }
    bool stateOn() const { return m_state; }

    // The key names of the maps in one protobuf track message. where says which message, and a
    // key is printed the first time any message has it.
    // Both also remember the track's flags, by uri, for flagsFor.
    void trackKeys(const char* where, const uint8_t* data, size_t size);
    void jsonTrackKeys(const char* where, const std::string& uri, const JsonValue& metadata);
    // The flags the last message naming the uri carried, known false when none did.
    TrackFlags flagsFor(const std::string& uri) const;

    // A transfer came in: its playback is shaped now and the next player state is too, both only
    // with CONNECT_VIDEO_TYPES=1.
    void transferred(const uint8_t* playback, size_t size);
    void playerState(const uint8_t* data, size_t size);

    size_t distinctKeys() const { return m_seen.size(); }

private:
    void log(const std::string&);
    void report(const char* where, const MapKeys&);

    bool m_keys;
    bool m_state;
    std::function<void(const std::string&)> m_log;
    std::set<std::string> m_seen;
    std::set<std::string> m_wheres;
    bool m_armed { false };
    void remember(const char* where, const std::string& uri, TrackFlags);
    std::vector<std::pair<std::string, TrackFlags>> m_flags;
};

} // namespace App
