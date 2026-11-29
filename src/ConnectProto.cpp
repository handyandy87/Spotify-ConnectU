#include "ConnectProto.h"

#include "ClientId.h"
#include "Protobuf.h"

namespace App {

namespace {

constexpr const char* kBase62 = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr uint32_t kMemberTypeConnectState = 2;
constexpr const char* kArtBase = "https://i.scdn.co/image/";

void writeTrack(ProtoWriter& out, uint32_t field, const ContextTrack& track)
{
    ProtoWriter provided;
    provided.string(1, track.uri);
    if (!track.uid.empty())
        provided.string(2, track.uid);
    provided.string(6, track.provider);
    out.message(field, provided);
}

ProtoWriter capabilities(const DeviceDescription& device)
{
    ProtoWriter out;
    out.varint(2, 1);
    out.varint(5, 1);
    out.varint(7, 1);
    out.varint(8, kVolumeSteps);
    out.string(9, "audio/track");
    out.string(9, "audio/episode");
    // CONNECT_VIDEO_TYPES=1 is a probe only: these two announce video types the app has no way to
    // play, to see what a phone sends a device that says it takes video. Off, nothing here is sent.
    if (device.videoTypes) {
        out.string(9, "video/episode");
        out.string(9, "video/track");
    }
    out.varint(10, 1);
    // The app has no volume of its own: phones hide their slider for a device that says so.
    out.varint(13, 1);
    out.varint(15, 1);
    out.varint(16, 1);
    out.varint(19, 1);
    out.varint(20, 1);
    out.varint(22, 1);
    if (device.gzipPushes)
        out.varint(23, 1);
    out.varint(25, 1);
    // supports_remote_sleep_timer, so phones show and set the timer.
    out.varint(34, 1);
    return out;
}

bool readContextTrack(const ProtoField& field, ContextTrack& out)
{
    ProtoReader reader(field);
    ProtoField item;
    std::string gidUri;
    while (reader.next(item)) {
        if (item.wireType != 2)
            continue;
        if (item.number == 1)
            out.uri = protoText(item);
        else if (item.number == 2)
            out.uid = protoText(item);
        else if (item.number == 3)
            gidUri = trackUriFromGid(item.data, item.size);
    }
    if (out.uri.empty())
        out.uri = gidUri;
    return !reader.failed();
}

bool readOrigin(const ProtoField& field, PlayOrigin& out)
{
    ProtoReader reader(field);
    ProtoField item;
    while (reader.next(item)) {
        if (item.wireType != 2)
            continue;
        switch (item.number) {
        case 1: out.featureIdentifier = protoText(item); break;
        case 2: out.featureVersion = protoText(item); break;
        case 3: out.viewUri = protoText(item); break;
        case 5: out.referrerIdentifier = protoText(item); break;
        case 6: out.deviceIdentifier = protoText(item); break;
        default: break;
        }
    }
    return !reader.failed();
}

bool readOptions(const ProtoField& field, bool& shuffle, bool& repeatContext, bool& repeatTrack)
{
    ProtoReader reader(field);
    ProtoField item;
    while (reader.next(item)) {
        if (item.wireType != 0)
            continue;
        if (item.number == 1)
            shuffle = item.value;
        else if (item.number == 2)
            repeatContext = item.value;
        else if (item.number == 3)
            repeatTrack = item.value;
    }
    return !reader.failed();
}

bool readContext(const ProtoField& field, TransferState& out)
{
    ProtoReader reader(field);
    ProtoField item;
    while (reader.next(item)) {
        if (item.wireType != 2)
            continue;
        if (item.number == 1)
            out.contextUri = protoText(item);
        else if (item.number == 2)
            out.contextUrl = protoText(item);
        else if (item.number == 5) {
            ProtoReader page(item);
            ProtoField pageField;
            std::string pageUrl;
            size_t before = out.contextTracks.size();
            while (page.next(pageField)) {
                if (pageField.wireType != 2)
                    continue;
                if (pageField.number == 1)
                    pageUrl = protoText(pageField);
                else if (pageField.number == 2)
                    out.nextPageUrl = protoText(pageField);
                else if (pageField.number == 4 && out.contextTracks.size() < kMaxContextTracks) {
                    ContextTrack track;
                    if (!readContextTrack(pageField, track))
                        return false;
                    if (!track.uri.empty())
                        out.contextTracks.push_back(track);
                }
            }
            if (page.failed())
                return false;
            if (out.contextTracks.size() == before && !pageUrl.empty() && out.pageUrls.size() < 16)
                out.pageUrls.push_back(pageUrl);
        }
    }
    return !reader.failed();
}

int64_t zigzag(uint64_t value)
{
    return static_cast<int64_t>(value >> 1) ^ -static_cast<int64_t>(value & 1);
}

// The cover closest to 640 wide without going over, else the smallest above it.
struct Cover {
    std::string fileId;
    int width { 0 };
    int size { 0 };
};

void readImages(const ProtoField& field, uint32_t imageNumber, std::vector<Cover>& covers)
{
    ProtoReader reader(field);
    ProtoField item;
    while (reader.next(item)) {
        if (item.number != imageNumber || item.wireType != 2 || covers.size() >= 16)
            continue;
        Cover cover;
        ProtoReader image(item);
        ProtoField part;
        while (image.next(part)) {
            if (part.number == 1 && part.wireType == 2 && part.size == 20)
                cover.fileId = hexString(part.data, part.size);
            else if (part.number == 2 && part.wireType == 0)
                cover.size = static_cast<int>(part.value);
            else if (part.number == 3 && part.wireType == 0)
                cover.width = static_cast<int>(zigzag(part.value));
        }
        if (!cover.fileId.empty())
            covers.push_back(cover);
    }
}

// Without widths, the size enum: DEFAULT 0 is about 300, LARGE 2 about 640.
int coverWidth(const Cover& cover)
{
    if (cover.width > 0)
        return cover.width;
    return cover.size == 2 ? 640 : cover.size == 1 ? 64 : cover.size == 3 ? 1280 : 300;
}

// The smallest cover, which a list row of 50 px or so draws.
std::string pickThumb(const std::vector<Cover>& covers)
{
    const Cover* best = nullptr;
    for (auto& cover : covers) {
        if (!best || coverWidth(cover) < coverWidth(*best))
            best = &cover;
    }
    return best ? kArtBase + best->fileId : std::string();
}

std::string pickCover(const std::vector<Cover>& covers)
{
    auto width = coverWidth;
    const Cover* best = nullptr;
    for (auto& cover : covers) {
        int w = width(cover);
        if (!best) {
            best = &cover;
            continue;
        }
        int b = width(*best);
        bool fits = w <= 640;
        bool bestFits = b <= 640;
        if ((fits && (!bestFits || w > b)) || (!fits && !bestFits && w < b))
            best = &cover;
    }
    return best ? kArtBase + best->fileId : std::string();
}

} // namespace

std::string hexString(const uint8_t* data, size_t size)
{
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out += digits[data[i] >> 4];
        out += digits[data[i] & 15];
    }
    return out;
}

std::string trackUriFromGid(const uint8_t* gid, size_t size)
{
    return uriFromGid("track", gid, size);
}

std::string uriFromGid(const char* kind, const uint8_t* gid, size_t size)
{
    if (size != 16)
        return { };
    // The 128-bit number in base 62, 22 digits, most significant first.
    uint8_t number[16];
    for (int i = 0; i < 16; ++i)
        number[i] = gid[i];
    char digits[22];
    for (int d = 21; d >= 0; --d) {
        uint32_t remainder = 0;
        for (int i = 0; i < 16; ++i) {
            uint32_t value = remainder << 8 | number[i];
            number[i] = static_cast<uint8_t>(value / 62);
            remainder = value % 62;
        }
        digits[d] = kBase62[remainder];
    }
    return std::string("spotify:") + kind + ":" + std::string(digits, 22);
}

bool isSpotifyUri(const std::string& uri, const char* kind)
{
    std::string prefix = std::string("spotify:") + kind + ":";
    if (uri.size() != prefix.size() + 22 || uri.compare(0, prefix.size(), prefix) != 0)
        return false;
    for (size_t i = prefix.size(); i < uri.size(); ++i) {
        char c = uri[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            return false;
    }
    return true;
}

std::vector<uint8_t> encodePlayerState(const PlayerState& state)
{
    ProtoWriter out;
    out.varint(1, state.positionAt);
    if (!state.contextUri.empty())
        out.string(2, state.contextUri);
    if (!state.contextUrl.empty())
        out.string(3, state.contextUrl);
    if (!state.origin.featureIdentifier.empty()) {
        ProtoWriter origin;
        origin.string(1, state.origin.featureIdentifier);
        if (!state.origin.featureVersion.empty())
            origin.string(2, state.origin.featureVersion);
        if (!state.origin.viewUri.empty())
            origin.string(3, state.origin.viewUri);
        if (!state.origin.referrerIdentifier.empty())
            origin.string(5, state.origin.referrerIdentifier);
        if (!state.origin.deviceIdentifier.empty())
            origin.string(6, state.origin.deviceIdentifier);
        out.message(5, origin);
    }
    if (!state.track.uri.empty()) {
        ProtoWriter index;
        index.varint(1, 0);
        index.varint(2, state.index);
        out.message(6, index);
        writeTrack(out, 7, state.track);
    }
    if (!state.playbackId.empty())
        out.string(8, state.playbackId);
    bool moving = state.playing && !state.paused && !state.buffering;
    out.doubleValue(9, moving ? 1.0 : 0.0);
    out.varint(10, static_cast<uint64_t>(state.positionMs));
    out.varint(11, static_cast<uint64_t>(state.durationMs));
    // Phones gray out play for a paused device unless all three are set, as librespot found.
    out.varint(12, state.playing);
    out.varint(13, state.paused);
    out.varint(14, state.buffering || state.paused);
    ProtoWriter options;
    options.varint(1, state.shuffle);
    options.varint(2, state.repeatContext);
    options.varint(3, state.repeatTrack);
    out.message(16, options);
    size_t prevStart = state.prevTracks.size() > kMaxPrevTracks ? state.prevTracks.size() - kMaxPrevTracks : 0;
    for (size_t i = prevStart; i < state.prevTracks.size(); ++i)
        writeTrack(out, 19, state.prevTracks[i]);
    for (size_t i = 0; i < state.nextTracks.size() && i < kMaxNextTracks; ++i)
        writeTrack(out, 20, state.nextTracks[i]);
    if (!state.sessionId.empty())
        out.string(23, state.sessionId);
    if (!state.queueRevision.empty())
        out.string(24, state.queueRevision);
    if (state.sleep != PlayerState::Sleep::None) {
        ProtoWriter sleep;
        ProtoWriter kind;
        if (state.sleep == PlayerState::Sleep::At) {
            kind.varint(1, state.sleepAt);
            sleep.message(2, kind);
        } else
            sleep.message(3, kind);
        out.message(38, sleep);
    }
    return out.data();
}

std::vector<uint8_t> encodePutStateRequest(const DeviceDescription& device, const PlayerState& state, const PutStateFields& fields)
{
    ProtoWriter info;
    info.varint(1, 1);
    info.varint(2, kFixedVolume);
    info.string(3, device.name);
    info.message(4, capabilities(device));
    info.string(6, device.softwareVersion);
    info.varint(7, kDeviceTypeGameConsole);
    info.string(9, kSpircVersion);
    info.string(10, device.deviceId);
    info.string(13, device.clientId);
    ProtoWriter playerState;
    playerState.data() = encodePlayerState(state);
    ProtoWriter deviceMessage;
    deviceMessage.message(1, info);
    deviceMessage.message(2, playerState);
    ProtoWriter out;
    out.message(2, deviceMessage);
    out.varint(3, kMemberTypeConnectState);
    out.varint(4, state.active);
    out.varint(5, static_cast<uint32_t>(fields.reason));
    if (!fields.lastCommandDevice.empty()) {
        out.string(7, fields.lastCommandDevice);
        out.varint(8, fields.lastCommandId);
    }
    if (state.active && state.startedPlayingAt)
        out.varint(9, state.startedPlayingAt);
    if (fields.hasBeenPlayingForMs)
        out.varint(11, fields.hasBeenPlayingForMs);
    out.varint(12, fields.clientTimestamp);
    return out.data();
}

bool parseCluster(const uint8_t* data, size_t size, Cluster& out)
{
    out = Cluster();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 0)
            out.changedAt = field.value;
        else if (field.number == 2 && field.wireType == 2)
            out.activeDeviceId = protoText(field);
        else if (field.number == 3 && field.wireType == 2) {
            ProtoReader player(field);
            ProtoField item;
            while (player.next(item)) {
                if (item.number == 1 && item.wireType == 0)
                    out.playerTimestamp = item.value;
                else if (item.number == 7 && item.wireType == 2) {
                    ProtoField uri;
                    if (protoFindBytes(item.data, item.size, 1, uri))
                        out.playerTrackUri = protoText(uri);
                } else if (item.number == 12 && item.wireType == 0)
                    out.playerPlaying = item.value != 0;
                else if (item.number == 13 && item.wireType == 0)
                    out.playerPaused = item.value != 0;
            }
            if (player.failed())
                return false;
            if (out.playerTrackUri.size() > 256)
                out.playerTrackUri.clear();
        } else if (field.number == 4 && field.wireType == 2) {
            if (out.devices.size() >= kMaxClusterDevices)
                continue;
            ClusterDevice device;
            ProtoReader entry(field);
            ProtoField part;
            while (entry.next(part)) {
                if (part.number == 1 && part.wireType == 2)
                    device.id = protoText(part);
                else if (part.number == 2 && part.wireType == 2) {
                    ProtoReader info(part);
                    ProtoField item;
                    int64_t volume = -1;
                    bool noVolume = false;
                    std::string brand;
                    while (info.next(item)) {
                        if (item.number < 32)
                            device.infoFields |= 1u << item.number;
                        if (item.number == 2 && item.wireType == 0)
                            volume = item.value <= 65535 ? static_cast<int64_t>(item.value) : -1;
                        else if (item.number == 4 && item.wireType == 2) {
                            uint64_t disabled = 0;
                            noVolume = protoFindVarint(item.data, item.size, 13, disabled) && disabled;
                        } else if (item.number == 3 && item.wireType == 2) {
                            device.name = protoText(item);
                            device.hasName = true;
                        } else if (item.number == 7 && item.wireType == 0) {
                            device.type = static_cast<uint32_t>(item.value);
                            device.hasType = true;
                        } else if (item.number == 10 && item.wireType == 2)
                            device.alias = protoText(item);
                        else if (item.number == 14 && item.wireType == 2)
                            brand = protoText(item);
                        else if (item.number == 15 && item.wireType == 2)
                            device.model = protoText(item);
                        else if (item.number == 18 && item.wireType == 2)
                            device.dedupId = protoText(item);
                        else if (item.number == 20 && item.wireType == 2 && device.aliasName.empty()) {
                            // A map entry: the alias id, then a DeviceAlias with display_name in 2.
                            ProtoReader aliasEntry(item);
                            ProtoField aliasPart;
                            while (aliasEntry.next(aliasPart))
                                if (aliasPart.number == 2 && aliasPart.wireType == 2) {
                                    ProtoReader alias(aliasPart);
                                    ProtoField aliasField;
                                    while (alias.next(aliasField))
                                        if (aliasField.number == 2 && aliasField.wireType == 2)
                                            device.aliasName = protoText(aliasField);
                                }
                        }
                    }
                    if (info.failed())
                        return false;
                    if (!device.model.empty() && !brand.empty() && device.model.compare(0, brand.size(), brand) != 0)
                        device.model = brand + " " + device.model;
                    device.volume = noVolume ? -1 : static_cast<int32_t>(volume);
                }
            }
            if (entry.failed())
                return false;
            if (device.id.empty())
                device.id.swap(device.alias);
            if (device.alias == device.id || device.alias.size() > 256)
                device.alias.clear();
            if (device.dedupId.size() > 256)
                device.dedupId.clear();
            if (device.model.size() > 128)
                device.model.clear();
            if (device.aliasName.size() > 128)
                device.aliasName.clear();
            if (!device.id.empty())
                out.devices.push_back(device);
        } else if (field.number == 5 && field.wireType == 2)
            out.transferData.assign(field.data, field.data + field.size);
    }
    return !reader.failed();
}

bool parseClusterUpdate(const uint8_t* data, size_t size, ClusterUpdate& out)
{
    out = ClusterUpdate();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 2) {
            if (!parseCluster(field.data, field.size, out.cluster))
                return false;
            out.hasCluster = true;
        } else if (field.number == 2 && field.wireType == 0)
            out.reason = static_cast<ClusterReason>(field.value <= 6 ? field.value : 0);
    }
    return !reader.failed();
}

bool parseTransferState(const uint8_t* data, size_t size, TransferState& out)
{
    out = TransferState();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.wireType != 2)
            continue;
        if (field.number == 1) {
            if (!readOptions(field, out.shuffle, out.repeatContext, out.repeatTrack))
                return false;
        } else if (field.number == 2) {
            ProtoReader playback(field);
            ProtoField item;
            while (playback.next(item)) {
                if (item.number == 1 && item.wireType == 0)
                    out.timestamp = static_cast<int64_t>(item.value);
                else if (item.number == 2 && item.wireType == 0)
                    out.positionMs = static_cast<int32_t>(item.value);
                else if (item.number == 4 && item.wireType == 0)
                    out.paused = item.value;
                else if (item.number == 5 && item.wireType == 2) {
                    if (!readContextTrack(item, out.current))
                        return false;
                }
            }
            if (playback.failed())
                return false;
        } else if (field.number == 3) {
            ProtoReader session(field);
            ProtoField item;
            while (session.next(item)) {
                if (item.wireType != 2)
                    continue;
                if (item.number == 1) {
                    if (!readOrigin(item, out.origin))
                        return false;
                } else if (item.number == 2) {
                    if (!readContext(item, out))
                        return false;
                } else if (item.number == 3)
                    out.currentUid = protoText(item);
            }
            if (session.failed())
                return false;
        } else if (field.number == 4) {
            ProtoReader queue(field);
            ProtoField item;
            while (queue.next(item)) {
                if (item.number != 1 || item.wireType != 2 || out.queue.size() >= kMaxNextTracks)
                    continue;
                ContextTrack track;
                if (!readContextTrack(item, track))
                    return false;
                track.provider = "queue";
                if (!track.uri.empty())
                    out.queue.push_back(track);
            }
            if (queue.failed())
                return false;
        }
    }
    if (out.positionMs < 0)
        out.positionMs = 0;
    return !reader.failed();
}

bool readTrackJson(const JsonValue& value, ContextTrack& out)
{
    if (!value.isObject())
        return false;
    out = ContextTrack();
    out.uri = value["uri"].string();
    out.uid = value["uid"].string();
    if (value["provider"].isString())
        out.provider = value["provider"].string();
    return !out.uri.empty();
}

bool readContextJson(const JsonValue& value, ContextPages& out)
{
    if (!value.isObject())
        return false;
    out.uri = value["uri"].string();
    out.url = value["url"].string();
    for (auto& page : value["pages"].items()) {
        size_t before = out.tracks.size();
        for (auto& track : page["tracks"].items()) {
            if (out.tracks.size() >= kMaxContextTracks)
                break;
            ContextTrack item;
            if (readTrackJson(track, item) && item.uri.compare(0, 8, "spotify:") == 0) {
                item.provider = "context";
                out.tracks.push_back(item);
            }
        }
        if (page["next_page_url"].isString())
            out.nextPageUrl = page["next_page_url"].string();
        if (out.tracks.size() == before && page["page_url"].isString() && out.pageUrls.size() < 16)
            out.pageUrls.push_back(page["page_url"].string());
    }
    return true;
}

std::vector<uint8_t> encodeExtendedMetadataRequest(const std::vector<std::string>& uris)
{
    ProtoWriter out;
    for (size_t i = 0; i < uris.size() && i < kMaxMetadataBatch; ++i) {
        ProtoWriter query;
        query.varint(1, isSpotifyUri(uris[i], "episode") ? kExtensionEpisodeV4Kind : kExtensionTrackV4);
        ProtoWriter entity;
        entity.string(1, uris[i]);
        entity.message(2, query);
        out.message(2, entity);
    }
    return out.data();
}

bool parseTrack(const uint8_t* data, size_t size, TrackInfo& out)
{
    out = TrackInfo();
    ProtoReader reader(data, size);
    ProtoField field;
    std::vector<Cover> covers;
    std::vector<Cover> groupCovers;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 2)
            out.uri = trackUriFromGid(field.data, field.size);
        else if (field.number == 2 && field.wireType == 2)
            out.name = protoText(field);
        else if (field.number == 3 && field.wireType == 2) {
            ProtoReader album(field);
            ProtoField item;
            while (album.next(item)) {
                if (item.number == 1 && item.wireType == 2)
                    out.albumUri = uriFromGid("album", item.data, item.size);
                else if (item.number == 2 && item.wireType == 2)
                    out.album = protoText(item);
                else if (item.number == 9 && item.wireType == 2) {
                    // A lone Image: read it as a group of one.
                    ProtoWriter group;
                    group.bytes(1, item.data, item.size);
                    ProtoField fake;
                    fake.data = group.data().data();
                    fake.size = group.data().size();
                    readImages(fake, 1, covers);
                } else if (item.number == 17 && item.wireType == 2)
                    readImages(item, 1, groupCovers);
            }
            if (album.failed())
                return false;
        } else if (field.number == 4 && field.wireType == 2) {
            ProtoField name, gid;
            if (out.artistUri.empty() && protoFindBytes(field.data, field.size, 1, gid))
                out.artistUri = uriFromGid("artist", gid.data, gid.size);
            if (protoFindBytes(field.data, field.size, 2, name) && out.artists.size() < 512) {
                if (!out.artists.empty())
                    out.artists += ", ";
                out.artists += protoText(name);
            }
        } else if (field.number == 7 && field.wireType == 0)
            out.durationMs = zigzag(field.value);
    }
    if (reader.failed())
        return false;
    out.artUrl = pickCover(groupCovers.empty() ? covers : groupCovers);
    out.thumbUrl = pickThumb(groupCovers.empty() ? covers : groupCovers);
    if (out.durationMs < 0)
        out.durationMs = 0;
    return !out.name.empty();
}

namespace {

// text cut to at most max bytes, back to the start of a UTF-8 character.
std::string cutText(const std::string& text, size_t max)
{
    if (text.size() <= max)
        return text;
    size_t end = max;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80)
        --end;
    return text.substr(0, end);
}

} // namespace

bool parseEpisode(const uint8_t* data, size_t size, TrackInfo& out)
{
    out = TrackInfo();
    out.episode = true;
    ProtoReader reader(data, size);
    ProtoField field;
    std::vector<Cover> covers;
    std::vector<Cover> showCovers;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 2)
            out.uri = uriFromGid("episode", field.data, field.size);
        else if (field.number == 2 && field.wireType == 2)
            out.name = protoText(field);
        else if (field.number == 7 && field.wireType == 0)
            out.durationMs = zigzag(field.value);
        else if (field.number == 64 && field.wireType == 2)
            out.description = cutText(protoText(field), kMaxShowNotes);
        else if (field.number == 68 && field.wireType == 2)
            readImages(field, 1, covers);
        else if (field.number == 71 && field.wireType == 2) {
            ProtoReader show(field);
            ProtoField item;
            while (show.next(item)) {
                if (item.number == 2 && item.wireType == 2)
                    out.show = protoText(item);
                else if (item.number == 69 && item.wireType == 2)
                    readImages(item, 1, showCovers);
            }
            if (show.failed())
                return false;
        }
    }
    if (reader.failed())
        return false;
    out.artists = out.show;
    out.album = out.show;
    out.artUrl = pickCover(covers.empty() ? showCovers : covers);
    out.thumbUrl = pickThumb(covers.empty() ? showCovers : covers);
    if (out.durationMs < 0)
        out.durationMs = 0;
    return !out.name.empty();
}

bool isPlayableUri(const std::string& uri)
{
    return isSpotifyUri(uri, "track") || isSpotifyUri(uri, "episode");
}

std::vector<uint8_t> encodeListCurrentStates(const std::string& userName, int32_t pageSize, const std::string& pageToken)
{
    ProtoWriter out;
    out.string(1, userName);
    out.varint(2, static_cast<uint64_t>(pageSize));
    if (!pageToken.empty())
        out.string(3, pageToken);
    return out.data();
}

bool parseListCurrentStates(const uint8_t* data, size_t size, std::vector<ResumePointEntry>& out, std::string& nextPageToken, size_t maxEntries)
{
    nextPageToken.clear();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number == 2 && field.wireType == 2) {
            nextPageToken = protoText(field);
            if (nextPageToken.size() > 512)
                nextPageToken.clear();
            continue;
        }
        if (field.number != 1 || field.wireType != 2 || out.size() >= maxEntries)
            continue;
        ResumePointEntry entry;
        // The newest revision's snapshot decides; revisions carry update_time (4) as a Timestamp.
        int64_t newest = -1;
        ProtoReader state(field);
        ProtoField part;
        while (state.next(part)) {
            if (part.number == 1 && part.wireType == 2)
                entry.uri = protoText(part);
            else if (part.number == 2 && part.wireType == 2) {
                int64_t when = 0;
                ProtoField stamp;
                uint64_t seconds = 0;
                if ((protoFindBytes(part.data, part.size, 4, stamp) || protoFindBytes(part.data, part.size, 3, stamp))
                    && protoFindVarint(stamp.data, stamp.size, 1, seconds))
                    when = static_cast<int64_t>(seconds);
                if (when < newest)
                    continue;
                newest = when;
                entry.positionMs = -1;
                entry.finished = false;
                ProtoField snapshot;
                if (!protoFindBytes(part.data, part.size, 2, snapshot))
                    continue;
                ProtoReader point(snapshot.data, snapshot.size);
                ProtoField kind;
                while (point.next(kind)) {
                    if (kind.number == 2 && kind.wireType == 2) {
                        uint64_t secs = 0, nanos = 0;
                        protoFindVarint(kind.data, kind.size, 1, secs);
                        protoFindVarint(kind.data, kind.size, 2, nanos);
                        if (secs <= 24 * 3600)
                            entry.positionMs = static_cast<int64_t>(secs) * 1000 + static_cast<int64_t>(nanos / 1000000);
                    } else if ((kind.number == 4 || kind.number == 8) && kind.wireType == 2)
                        entry.finished = true;
                }
                if (point.failed())
                    return false;
            }
        }
        if (state.failed())
            return false;
        if (isSpotifyUri(entry.uri, "episode"))
            out.push_back(entry);
    }
    return !reader.failed();
}

std::vector<uint8_t> encodeCreateResumePoint(const std::string& userName, const std::string& uri, int64_t positionMs, uint64_t unixMs)
{
    ProtoWriter position;
    position.varint(1, static_cast<uint64_t>(positionMs / 1000));
    if (positionMs % 1000)
        position.varint(2, static_cast<uint64_t>(positionMs % 1000) * 1000000);
    ProtoWriter point;
    point.message(2, position);
    ProtoWriter stamp;
    stamp.varint(1, unixMs / 1000);
    ProtoWriter revision;
    revision.message(2, point);
    revision.message(3, stamp);
    ProtoWriter out;
    out.string(1, userName);
    out.string(2, uri);
    out.message(4, revision);
    return out.data();
}

bool parseExtendedMetadataResponse(const uint8_t* data, size_t size, std::vector<TrackInfo>& out)
{
    out.clear();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number != 2 || field.wireType != 2)
            continue;
        uint64_t kind = 0;
        protoFindVarint(field.data, field.size, 2, kind);
        if (kind != kExtensionTrackV4 && kind != kExtensionEpisodeV4Kind)
            continue;
        ProtoReader array(field);
        ProtoField entry;
        while (array.next(entry)) {
            if (entry.number != 3 || entry.wireType != 2)
                continue;
            ProtoReader item(entry);
            ProtoField part;
            uint64_t status = 0;
            std::string uri;
            ProtoField any;
            bool hasAny = false;
            while (item.next(part)) {
                if (part.number == 1 && part.wireType == 2)
                    protoFindVarint(part.data, part.size, 1, status);
                else if (part.number == 2 && part.wireType == 2)
                    uri = protoText(part);
                else if (part.number == 3 && part.wireType == 2) {
                    any = part;
                    hasAny = true;
                }
            }
            if (item.failed())
                return false;
            ProtoField value;
            if (status != 200 || !hasAny || !protoFindBytes(any.data, any.size, 2, value))
                continue;
            TrackInfo track;
            if (kind == kExtensionEpisodeV4Kind ? !parseEpisode(value.data, value.size, track) : !parseTrack(value.data, value.size, track))
                continue;
            if (!uri.empty())
                track.uri = uri;
            out.push_back(track);
        }
        if (array.failed())
            return false;
    }
    return !reader.failed();
}

std::vector<uint8_t> encodeCollectionWrite(const std::string& userName, const std::string& set, const std::string& uri, bool remove,
    int64_t addedAtSeconds)
{
    ProtoWriter item;
    item.string(1, uri);
    if (remove)
        item.varint(3, 1);
    else
        item.varint(2, static_cast<uint64_t>(addedAtSeconds));
    ProtoWriter out;
    out.string(1, userName);
    out.string(2, set);
    out.message(3, item);
    return out.data();
}

std::vector<uint8_t> encodeCollectionContains(const std::string& userName, const std::string& set, const std::vector<std::string>& uris)
{
    ProtoWriter out;
    out.string(1, userName);
    out.string(2, set);
    for (auto& uri : uris) {
        ProtoWriter item;
        item.string(1, uri);
        out.message(3, item);
    }
    return out.data();
}

bool parseCollectionContains(const uint8_t* data, size_t size, std::vector<bool>& found)
{
    found.clear();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number != 1 || found.size() > 4096)
            continue;
        if (field.wireType == 0)
            found.push_back(field.value != 0);
        else if (field.wireType == 2) {
            // Packed: one varint each, and a bool's varint is a single byte.
            for (size_t i = 0; i < field.size; ++i) {
                if (field.data[i] & 0x80)
                    return false;
                found.push_back(field.data[i] != 0);
            }
        }
    }
    return !reader.failed();
}

} // namespace App
