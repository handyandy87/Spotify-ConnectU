#include "Shape.h"

#include <cctype>

namespace App {

namespace {

constexpr int kMaxDepth = 12;
constexpr size_t kMaxKeysPerScan = 64;

// UTF-8 with no control characters but tab, CR and LF.
bool printableText(const uint8_t* data, size_t size)
{
    if (!size)
        return false;
    size_t at = 0;
    while (at < size) {
        uint8_t c = data[at];
        if (c < 0x80) {
            if ((c < 0x20 && c != '\t' && c != '\r' && c != '\n') || c == 0x7f)
                return false;
            ++at;
            continue;
        }
        size_t more = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : 0;
        if (!more || c == 0xc0 || c == 0xc1 || size - at <= more)
            return false;
        for (size_t i = 1; i <= more; ++i)
            if ((data[at + i] & 0xc0) != 0x80)
                return false;
        if (c == 0xc2 && data[at + 1] < 0xa0)
            return false;
        at += more + 1;
    }
    return true;
}

// A line with its "(n)" lengths cut out, so two fields that differ only in length fold together.
std::string withoutLengths(const std::string& line)
{
    std::string out;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '(') {
            size_t end = line.find(')', i);
            bool digits = end != std::string::npos && end > i + 1;
            for (size_t j = i + 1; digits && j < end; ++j)
                digits = isdigit(static_cast<unsigned char>(line[j])) != 0;
            if (digits) {
                i = end;
                continue;
            }
        }
        out += line[i];
    }
    return out;
}

bool shape(const uint8_t* data, size_t size, int depth, std::vector<std::string>& out)
{
    if (depth > kMaxDepth)
        return false;
    std::vector<std::vector<std::string>> rendered;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        std::string head = "f" + std::to_string(field.number);
        std::vector<std::string> lines;
        if (field.wireType == 0)
            lines.push_back(field.value < 64 ? head + " varint=" + std::to_string(field.value) : head + " varint");
        else if (field.wireType == 1)
            lines.push_back(head + " fixed64");
        else if (field.wireType == 5)
            lines.push_back(head + " fixed32");
        else {
            bool text = printableText(field.data, field.size);
            std::vector<std::string> nested;
            bool isMessage = field.size >= 2 && !text && shape(field.data, field.size, depth + 1, nested);
            std::string length = "(" + std::to_string(field.size) + ")";
            if (isMessage) {
                lines.push_back(head + " msg" + length);
                for (auto& line : nested)
                    lines.push_back("  " + line);
            } else
                lines.push_back(head + (text ? " string" : " bytes") + length);
        }
        rendered.push_back(std::move(lines));
    }
    if (reader.failed())
        return false;
    auto same = [&](size_t a, size_t b) {
        if (rendered[a].size() != rendered[b].size())
            return false;
        for (size_t k = 0; k < rendered[a].size(); ++k)
            if (withoutLengths(rendered[a][k]) != withoutLengths(rendered[b][k]))
                return false;
        return true;
    };
    for (size_t i = 0; i < rendered.size();) {
        size_t j = i + 1;
        while (j < rendered.size() && same(i, j))
            ++j;
        std::vector<std::string> lines = rendered[i];
        if (j - i > 1)
            lines[0] += " x" + std::to_string(j - i);
        out.insert(out.end(), lines.begin(), lines.end());
        i = j;
    }
    return true;
}

// A message whose only fields are 1 and 2, both text: one entry of a protobuf string map.
bool mapEntry(const ProtoField& field, std::string& key)
{
    ProtoReader reader(field);
    ProtoField item;
    bool hasKey = false;
    bool hasValue = false;
    while (reader.next(item)) {
        if (item.wireType != 2 || (item.number != 1 && item.number != 2))
            return false;
        if (item.number == 1) {
            if (hasKey || !printableText(item.data, item.size))
                return false;
            key = protoText(item);
            hasKey = true;
        } else {
            if (hasValue)
                return false;
            hasValue = true;
        }
    }
    return !reader.failed() && hasKey && hasValue;
}

void collectKeys(const uint8_t* data, size_t size, int depth, MapKeys& out)
{
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.wireType != 2 || field.size < 2 || out.names.size() >= kMaxKeysPerScan)
            continue;
        std::string key;
        if (mapEntry(field, key)) {
            if (plainKeyName(key))
                out.names.push_back(key);
            else
                ++out.other;
        } else if (depth < 1 && !printableText(field.data, field.size))
            collectKeys(field.data, field.size, depth + 1, out);
    }
}

// The text of a map entry's key and value, false when the field isn't one.
bool mapEntryText(const ProtoField& field, std::string& key, std::string& value)
{
    ProtoReader reader(field);
    ProtoField item;
    bool hasKey = false;
    bool hasValue = false;
    while (reader.next(item)) {
        if (item.wireType != 2 || (item.number != 1 && item.number != 2) || !printableText(item.data, item.size))
            return false;
        if (item.number == 1) {
            if (hasKey)
                return false;
            key = protoText(item);
            hasKey = true;
        } else {
            if (hasValue)
                return false;
            value = protoText(item);
            hasValue = true;
        }
    }
    return !reader.failed() && hasKey && hasValue;
}

constexpr const char* kVideoIdKey = "associated_video_id";
constexpr const char* kRenderingKey = "video_rendering_enabled";

void takeFlag(TrackFlags& flags, const std::string& key, const std::string& value)
{
    if (key == kVideoIdKey) {
        flags.hasVideoId = true;
        flags.videoIdLength = value.size();
        flags.videoIdHead.clear();
        for (size_t i = 0; i < value.size() && i < 4; ++i)
            flags.videoIdHead += isalnum(static_cast<unsigned char>(value[i])) ? value[i] : '?';
    } else if (key == kRenderingKey) {
        flags.hasRendering = true;
        flags.rendering = value == "true" || value == "false" || value == "0" || value == "1" ? value : "other";
    }
}

void collectFlags(const uint8_t* data, size_t size, int depth, TrackFlags& flags)
{
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.wireType != 2 || field.size < 2)
            continue;
        std::string key, value;
        if (mapEntryText(field, key, value))
            takeFlag(flags, key, value);
        else if (depth < 1 && !printableText(field.data, field.size))
            collectFlags(field.data, field.size, depth + 1, flags);
    }
}

} // namespace

TrackFlags protoTrackFlags(const uint8_t* data, size_t size, std::string& uri)
{
    TrackFlags flags;
    ProtoField field;
    uri = protoFindBytes(data, size, 1, field) && printableText(field.data, field.size) ? protoText(field) : std::string();
    collectFlags(data, size, 0, flags);
    return flags;
}

TrackFlags jsonTrackFlags(const JsonValue& metadata)
{
    TrackFlags flags;
    if (!metadata.isObject())
        return flags;
    for (auto& member : metadata.members())
        if (member.second.isString())
            takeFlag(flags, member.first, member.second.string());
    return flags;
}

std::string trackFlagsLine(size_t n, const TrackFlags& flags, const char* field38)
{
    std::string line = "shape: track " + std::to_string(n) + ": associated_video_id ";
    if (flags.hasVideoId)
        line += "present, length " + std::to_string(flags.videoIdLength) + ", first 4 chars " + flags.videoIdHead;
    else
        line += "absent, length 0, first 4 chars none";
    line += std::string("; video_rendering_enabled ") + (flags.hasRendering ? flags.rendering : std::string("absent"));
    line += std::string("; field 38 ") + field38;
    line += flags.known ? "; from " + flags.where : std::string("; from no message");
    return line;
}

std::vector<std::string> protoShape(const uint8_t* data, size_t size, bool& ok)
{
    std::vector<std::string> out;
    ok = shape(data, size, 0, out);
    if (!ok)
        out.clear();
    return out;
}

void logProtoShape(const std::function<void(const std::string&)>& log, const std::string& title, const uint8_t* data, size_t size)
{
    if (!log)
        return;
    bool ok = false;
    auto lines = protoShape(data, size, ok);
    if (!ok) {
        log("shape: " + title + ": " + std::to_string(size) + " bytes, not a message");
        return;
    }
    log("shape: " + title + ": " + std::to_string(size) + " bytes, " + std::to_string(lines.size()) + " lines");
    for (size_t i = 0; i < lines.size() && i < kMaxShapeLines; ++i)
        log("shape:   " + lines[i]);
    if (lines.size() > kMaxShapeLines)
        log("shape:   ... " + std::to_string(lines.size() - kMaxShapeLines) + " more lines cut");
}

std::string anyTypeName(const std::string& typeUrl)
{
    static const std::string prefix = "type.googleapis.com/spotify.";
    if (typeUrl.compare(0, prefix.size(), prefix) != 0 || typeUrl.size() > prefix.size() + 80 || typeUrl.size() == prefix.size())
        return "<other>";
    for (size_t i = prefix.size(); i < typeUrl.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(typeUrl[i]);
        if (!isalnum(c) && c != '_' && c != '.')
            return "<other>";
    }
    if (!isalpha(static_cast<unsigned char>(typeUrl[prefix.size()])))
        return "<other>";
    return typeUrl.substr(prefix.size() - 8);
}

bool protoFindPath(const uint8_t* data, size_t size, std::initializer_list<uint32_t> path, ProtoField& out)
{
    for (uint32_t number : path) {
        if (!protoFindBytes(data, size, number, out))
            return false;
        data = out.data;
        size = out.size;
    }
    return path.size() > 0;
}

bool plainKeyName(const std::string& name)
{
    if (name.size() < 2 || name.size() > 48 || !isalpha(static_cast<unsigned char>(name[0])))
        return false;
    bool separator = false;
    bool allHex = true;
    for (char c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (!isalnum(u) && c != '_' && c != '.' && c != '-')
            return false;
        if (c == '_' || c == '.' || c == '-')
            separator = true;
        if (!isxdigit(u))
            allHex = false;
    }
    if (!separator && name.size() >= 20)
        return false;
    return !(allHex && name.size() >= 16);
}

MapKeys protoMapKeys(const uint8_t* data, size_t size)
{
    MapKeys out;
    collectKeys(data, size, 0, out);
    return out;
}

MapKeys jsonMapKeys(const JsonValue& object)
{
    MapKeys out;
    if (!object.isObject())
        return out;
    for (auto& member : object.members()) {
        if (out.names.size() >= kMaxKeysPerScan)
            break;
        if (plainKeyName(member.first))
            out.names.push_back(member.first);
        else
            ++out.other;
    }
    return out;
}

ShapeProbe::ShapeProbe(bool keys, bool state, std::function<void(const std::string&)> log)
    : m_keys(keys)
    , m_state(state)
    , m_log(std::move(log))
{
}

void ShapeProbe::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

void ShapeProbe::report(const char* where, const MapKeys& found)
{
    size_t fresh = 0;
    for (auto& name : found.names) {
        if (m_seen.insert(name).second) {
            ++fresh;
            log("shape: map key " + name + " (" + where + ")");
        }
    }
    bool first = m_wheres.insert(where).second;
    if (fresh || first)
        log(std::string("shape: ") + where + ": " + std::to_string(found.names.size()) + " map keys, " + std::to_string(fresh) + " new, "
            + std::to_string(found.other) + " not printed, " + std::to_string(m_seen.size()) + " distinct so far");
}

void ShapeProbe::trackKeys(const char* where, const uint8_t* data, size_t size)
{
    if (!m_keys)
        return;
    report(where, protoMapKeys(data, size));
    std::string uri;
    TrackFlags flags = protoTrackFlags(data, size, uri);
    remember(where, uri, flags);
}

void ShapeProbe::jsonTrackKeys(const char* where, const std::string& uri, const JsonValue& metadata)
{
    if (!m_keys)
        return;
    report(where, jsonMapKeys(metadata));
    if (!uri.empty())
        remember(where, uri, jsonTrackFlags(metadata));
}

void ShapeProbe::remember(const char* where, const std::string& uri, TrackFlags flags)
{
    if (uri.empty())
        return;
    flags.known = true;
    flags.where = where;
    for (auto it = m_flags.begin(); it != m_flags.end(); ++it) {
        if (it->first == uri) {
            m_flags.erase(it);
            break;
        }
    }
    m_flags.emplace_back(uri, std::move(flags));
    if (m_flags.size() > kRememberedTracks)
        m_flags.erase(m_flags.begin());
}

TrackFlags ShapeProbe::flagsFor(const std::string& uri) const
{
    for (auto& entry : m_flags)
        if (entry.first == uri)
            return entry.second;
    return TrackFlags();
}

void ShapeProbe::transferred(const uint8_t* playback, size_t size)
{
    if (!m_state)
        return;
    logProtoShape(m_log, "transfer playback", playback, size);
    m_armed = true;
}

void ShapeProbe::playerState(const uint8_t* data, size_t size)
{
    if (!m_state || !m_armed)
        return;
    m_armed = false;
    logProtoShape(m_log, "first player state after the transfer", data, size);
}

} // namespace App
