#include "CatalogProto.h"

#include "ConnectProto.h"
#include "Protobuf.h"

#include <cstdio>
#include <cstdlib>

namespace App {

namespace {

int64_t signedValue(uint64_t value)
{
    return static_cast<int64_t>(value >> 1) ^ -static_cast<int64_t>(value & 1);
}

std::string capped(const ProtoField& field)
{
    return protoText(field).substr(0, kMaxText);
}

struct Image {
    std::string url;
    int width { 0 };
};

// The width an Image says, or its size enum's: SMALL 64, DEFAULT 300, LARGE 640, XLARGE 1280.
int imageWidth(int width, int sizeEnum)
{
    if (width > 0)
        return width;
    return sizeEnum == 1 ? 64 : sizeEnum == 2 ? 640 : sizeEnum == 3 ? 1280 : 300;
}

void readImage(const ProtoField& field, std::vector<Image>& images)
{
    if (images.size() >= 16)
        return;
    ProtoReader reader(field);
    ProtoField part;
    std::string url;
    int width = 0;
    int sizeEnum = 0;
    while (reader.next(part)) {
        if (part.number == 1 && part.wireType == 2 && part.size == 20)
            url = imageUrl(part.data, part.size);
        else if (part.number == 2 && part.wireType == 0)
            sizeEnum = static_cast<int>(part.value);
        else if (part.number == 3 && part.wireType == 0)
            width = static_cast<int>(signedValue(part.value));
    }
    if (!url.empty())
        images.push_back({ url, imageWidth(width, sizeEnum) });
}

// An ImageGroup: its Images are field 1.
void readImageGroup(const ProtoField& field, std::vector<Image>& images)
{
    ProtoReader reader(field);
    ProtoField item;
    while (reader.next(item)) {
        if (item.number == 1 && item.wireType == 2)
            readImage(item, images);
    }
}

Covers pickCovers(const std::vector<Image>& images)
{
    Covers covers;
    const Image* art = nullptr;
    const Image* thumb = nullptr;
    for (auto& image : images) {
        if (!art || std::abs(image.width - 300) < std::abs(art->width - 300))
            art = &image;
        if (!thumb || image.width < thumb->width)
            thumb = &image;
    }
    if (art)
        covers.art = art->url;
    if (thumb)
        covers.thumb = thumb->url;
    return covers;
}

// gid and name, the two fields every entity has as 1 and 2.
void readGidAndName(const ProtoField& field, const char* kind, CatalogItem& item)
{
    if (field.number == 1 && field.wireType == 2)
        item.uri = uriFromGid(kind, field.data, field.size);
    else if (field.number == 2 && field.wireType == 2)
        item.title = capped(field);
}

// A nested Artist as a track or album lists it: its name joins the subtitle, the first one's uri is
// kept.
void readArtistRef(const ProtoField& field, CatalogItem& item)
{
    CatalogItem artist;
    ProtoReader reader(field);
    ProtoField part;
    while (reader.next(part))
        readGidAndName(part, "artist", artist);
    if (artist.title.empty() || item.subtitle.size() > 512)
        return;
    if (!item.subtitle.empty())
        item.subtitle += ", ";
    item.subtitle += artist.title;
    if (item.artistUri.empty())
        item.artistUri = artist.uri;
}

const char* albumTypeName(uint64_t type)
{
    switch (type) {
    case 1: return "album";
    case 2: return "single";
    case 3: return "compilation";
    case 4: return "ep";
    default: return "album";
    }
}

int readYear(const ProtoField& field, std::string* date)
{
    int64_t year = 0, month = 0, day = 0;
    ProtoReader reader(field);
    ProtoField part;
    while (reader.next(part)) {
        if (part.wireType != 0)
            continue;
        if (part.number == 1)
            year = signedValue(part.value);
        else if (part.number == 2)
            month = signedValue(part.value);
        else if (part.number == 3)
            day = signedValue(part.value);
    }
    if (year < 1000 || year > 9999)
        return 0;
    if (date) {
        char text[16];
        if (month >= 1 && month <= 12 && day >= 1 && day <= 31)
            snprintf(text, sizeof(text), "%04d-%02d-%02d", static_cast<int>(year), static_cast<int>(month), static_cast<int>(day));
        else
            snprintf(text, sizeof(text), "%04d", static_cast<int>(year));
        *date = text;
    }
    return static_cast<int>(year);
}

// An Album message as a row: what a track's album or an artist's group carries, or the whole one.
bool readAlbum(const uint8_t* data, size_t size, CatalogItem& album, std::vector<CatalogItem>* tracks)
{
    album = CatalogItem();
    album.type = "album";
    std::vector<Image> images;
    std::vector<Image> groupImages;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        readGidAndName(field, "album", album);
        if (field.number == 3 && field.wireType == 2)
            readArtistRef(field, album);
        else if (field.number == 4 && field.wireType == 0)
            album.albumType = albumTypeName(field.value);
        else if (field.number == 6 && field.wireType == 2)
            album.year = readYear(field, &album.date);
        else if (field.number == 9 && field.wireType == 2)
            readImage(field, images);
        else if (field.number == 17 && field.wireType == 2)
            readImageGroup(field, groupImages);
        else if (field.number == 11 && field.wireType == 2 && tracks) {
            ProtoReader disc(field);
            ProtoField part;
            while (disc.next(part)) {
                if (part.number != 3 || part.wireType != 2 || tracks->size() >= kMaxAlbumTracks)
                    continue;
                CatalogItem track;
                if (parseTrackItem(part.data, part.size, track) || !track.uri.empty())
                    tracks->push_back(track);
            }
            if (disc.failed())
                return false;
        }
    }
    if (reader.failed())
        return false;
    if (album.albumType.empty())
        album.albumType = "album";
    album.covers = pickCovers(groupImages.empty() ? images : groupImages);
    if (tracks) {
        for (auto& track : *tracks) {
            if (track.album.empty())
                track.album = album.title;
            if (track.albumUri.empty())
                track.albumUri = album.uri;
            if (track.covers.art.empty())
                track.covers = album.covers;
            if (track.subtitle.empty()) {
                track.subtitle = album.subtitle;
                track.artistUri = album.artistUri;
            }
        }
        album.count = static_cast<int64_t>(tracks->size());
    }
    return !album.uri.empty() || !album.title.empty();
}

bool readArtist(const uint8_t* data, size_t size, CatalogItem& artist)
{
    artist = CatalogItem();
    artist.type = "artist";
    std::vector<Image> images;
    std::vector<Image> groupImages;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        readGidAndName(field, "artist", artist);
        if (field.number == 11 && field.wireType == 2)
            readImage(field, images);
        else if (field.number == 17 && field.wireType == 2)
            readImageGroup(field, groupImages);
    }
    if (reader.failed())
        return false;
    artist.covers = pickCovers(groupImages.empty() ? images : groupImages);
    return !artist.uri.empty();
}

// An AlbumGroup: one release in its versions, of which the first is listed.
void readAlbumGroup(const ProtoField& field, std::vector<CatalogItem>& out)
{
    if (out.size() >= kMaxArtistGroup)
        return;
    ProtoField first;
    if (!protoFindBytes(field.data, field.size, 1, first))
        return;
    CatalogItem album;
    if (readAlbum(first.data, first.size, album, nullptr) && !album.uri.empty())
        out.push_back(album);
}

void readListAttributes(const ProtoField& field, PlaylistContent* content, CatalogItem* item)
{
    std::string title, description, picture, small, large;
    ProtoReader reader(field);
    ProtoField part;
    while (reader.next(part)) {
        if (part.wireType != 2)
            continue;
        if (part.number == 1)
            title = capped(part);
        else if (part.number == 2)
            description = capped(part);
        else if (part.number == 3 && part.size >= 16 && part.size <= 32)
            picture = imageUrl(part.data, part.size);
        else if (part.number == 13) {
            ProtoField name, url;
            if (!protoFindBytes(part.data, part.size, 1, name) || !protoFindBytes(part.data, part.size, 2, url))
                continue;
            std::string target = protoText(name);
            std::string link = protoText(url);
            if (link.size() > 512 || link.compare(0, 8, "https://") != 0)
                continue;
            if (target == "small")
                small = link;
            else if (target == "default" || (target == "large" && large.empty()))
                large = link;
        }
    }
    Covers covers;
    covers.art = !large.empty() ? large : !picture.empty() ? picture : small;
    covers.thumb = !small.empty() ? small : covers.art;
    if (content) {
        content->title = title;
        content->description = description;
        content->covers = covers;
    }
    if (item) {
        item->title = title;
        item->description = description;
        item->covers = covers;
    }
}

void readMetaItem(const ProtoField& field, CatalogItem& item)
{
    ProtoReader reader(field);
    ProtoField part;
    while (reader.next(part)) {
        if (part.number == 2 && part.wireType == 2)
            readListAttributes(part, nullptr, &item);
        else if (part.number == 3 && part.wireType == 0)
            item.count = static_cast<int64_t>(static_cast<int32_t>(part.value));
        else if (part.number == 5 && part.wireType == 2)
            item.subtitle = capped(part);
    }
}

std::string percentDecoded(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+')
            out += ' ';
        else if (text[i] == '%' && i + 2 < text.size()) {
            char hex[3] = { text[i + 1], text[i + 2], 0 };
            char* end = nullptr;
            long value = strtol(hex, &end, 16);
            if (end == hex + 2) {
                out += static_cast<char>(value);
                i += 2;
            } else
                out += text[i];
        } else
            out += text[i];
    }
    return out;
}

const char kBase62Digits[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

} // namespace

std::string imageUrl(const uint8_t* fileId, size_t size)
{
    return "https://i.scdn.co/image/" + hexString(fileId, size);
}

void appendCatalogItem(std::string& out, const CatalogItem& item)
{
    auto field = [&out](const char* name, const std::string& value) {
        out += ",\"";
        out += name;
        out += "\":";
        jsonAppendString(out, value);
    };
    auto number = [&out](const char* name, int64_t value) {
        out += ",\"";
        out += name;
        out += "\":" + std::to_string(value);
    };
    auto flag = [&out](const char* name, bool value) {
        out += ",\"";
        out += name;
        out += value ? "\":true" : "\":false";
    };
    out += "{\"type\":";
    jsonAppendString(out, item.type);
    field("uri", item.uri);
    field("title", item.title);
    const std::string& type = item.type;
    if (type == "track") {
        field("artist", item.subtitle);
        field("artistUri", item.artistUri);
        field("album", item.album);
        field("albumUri", item.albumUri);
        field("art", item.covers.art);
        field("thumb", item.covers.thumb);
        number("durationMs", item.durationMs);
        flag("liked", item.liked);
        flag("playable", item.playable);
    } else if (type == "album") {
        field("artist", item.subtitle);
        number("year", item.year);
        field("art", item.covers.art);
        field("thumb", item.covers.thumb);
        flag("liked", item.liked);
    } else if (type == "artist") {
        field("art", item.covers.art);
        field("thumb", item.covers.thumb);
        flag("liked", item.liked);
    } else if (type == "playlist") {
        field("owner", item.subtitle);
        number("count", item.count);
        field("art", item.covers.art);
        field("thumb", item.covers.thumb);
        number("depth", item.depth);
    } else if (type == "folder") {
        number("count", item.count);
        number("depth", item.depth);
    } else if (type == "show") {
        field("publisher", item.subtitle);
        field("art", item.covers.art);
        field("thumb", item.covers.thumb);
        flag("liked", item.liked);
    } else if (type == "episode") {
        number("durationMs", item.durationMs);
        field("date", item.date);
        field("art", item.covers.art);
        field("thumb", item.covers.thumb);
        flag("playable", false);
    }
    out += '}';
}

bool parsePlaylistContent(const uint8_t* data, size_t size, PlaylistContent& out)
{
    out = PlaylistContent();
    std::vector<CatalogItem> metas;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number == 2 && field.wireType == 0)
            out.length = static_cast<int64_t>(static_cast<int32_t>(field.value));
        else if (field.number == 3 && field.wireType == 2)
            readListAttributes(field, &out, nullptr);
        else if (field.number == 16 && field.wireType == 2)
            out.owner = capped(field);
        else if (field.number == 5 && field.wireType == 2) {
            ProtoReader contents(field);
            ProtoField part;
            while (contents.next(part)) {
                if (part.number == 1 && part.wireType == 0)
                    out.position = static_cast<int64_t>(static_cast<int32_t>(part.value));
                else if (part.number == 2 && part.wireType == 0)
                    out.truncated = part.value != 0;
                else if (part.number == 3 && part.wireType == 2 && out.items.size() < kMaxListItems) {
                    ProtoField uri;
                    CatalogItem item;
                    if (protoFindBytes(part.data, part.size, 1, uri) && uri.size <= 512)
                        item.uri = protoText(uri);
                    out.items.push_back(item);
                } else if (part.number == 4 && part.wireType == 2 && metas.size() < kMaxListItems) {
                    CatalogItem meta;
                    readMetaItem(part, meta);
                    metas.push_back(meta);
                }
            }
            if (contents.failed())
                return false;
        }
    }
    if (reader.failed())
        return false;
    // The rootlist's meta items line up with its items one for one.
    if (metas.size() == out.items.size()) {
        for (size_t i = 0; i < metas.size(); ++i) {
            std::string uri = out.items[i].uri;
            out.items[i] = metas[i];
            out.items[i].uri = uri;
        }
    }
    for (auto& item : out.items) {
        std::string kind = uriKind(item.uri);
        item.type = kind.empty() ? "other" : kind;
    }
    return true;
}

std::vector<CatalogItem> flattenRootlist(const std::vector<CatalogItem>& items)
{
    static const std::string start = "spotify:start-group:";
    static const std::string end = "spotify:end-group:";
    std::vector<CatalogItem> out;
    std::vector<size_t> open;
    for (auto& item : items) {
        if (item.uri.compare(0, start.size(), start) == 0) {
            if (open.size() >= 16)
                continue;
            CatalogItem folder;
            folder.type = "folder";
            folder.uri = item.uri;
            std::string rest = item.uri.substr(start.size());
            size_t colon = rest.find(':');
            folder.title = colon == std::string::npos ? std::string() : percentDecoded(rest.substr(colon + 1)).substr(0, kMaxText);
            if (folder.title.empty())
                folder.title = "Folder";
            folder.depth = static_cast<int>(open.size());
            folder.count = 0;
            open.push_back(out.size());
            out.push_back(folder);
        } else if (item.uri.compare(0, end.size(), end) == 0) {
            if (!open.empty())
                open.pop_back();
        } else if (uriKind(item.uri) == "playlist") {
            CatalogItem playlist = item;
            playlist.type = "playlist";
            playlist.depth = static_cast<int>(open.size());
            for (size_t at : open)
                ++out[at].count;
            out.push_back(playlist);
        }
    }
    return out;
}

std::vector<uint8_t> encodeCollectionPage(const std::string& userName, const std::string& set, const std::string& token, int limit)
{
    ProtoWriter out;
    out.string(1, userName);
    out.string(2, set);
    if (!token.empty())
        out.string(3, token);
    out.varint(4, static_cast<uint64_t>(limit));
    return out.data();
}

bool parseCollectionPage(const uint8_t* data, size_t size, CollectionPage& out)
{
    out = CollectionPage();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 2) {
            std::string uri;
            bool removed = false;
            ProtoReader item(field);
            ProtoField part;
            while (item.next(part)) {
                if (part.number == 1 && part.wireType == 2 && part.size <= 512)
                    uri = protoText(part);
                else if (part.number == 3 && part.wireType == 0)
                    removed = part.value != 0;
            }
            if (item.failed())
                return false;
            if (!removed && !uri.empty() && out.uris.size() < kMaxListItems)
                out.uris.push_back(uri);
        } else if (field.number == 2 && field.wireType == 2 && field.size <= 1024)
            out.nextToken = protoText(field);
    }
    return !reader.failed();
}

std::vector<uint8_t> encodeMetadataRequest(const std::vector<std::pair<std::string, uint32_t>>& entities)
{
    ProtoWriter out;
    for (size_t i = 0; i < entities.size() && i < kMaxMetadataBatch; ++i) {
        ProtoWriter query;
        query.varint(1, entities[i].second);
        ProtoWriter entity;
        entity.string(1, entities[i].first);
        entity.message(2, query);
        out.message(2, entity);
    }
    return out.data();
}

bool parseMetadataEntities(const uint8_t* data, size_t size, uint32_t kind, std::vector<std::pair<std::string, std::string>>& out)
{
    out.clear();
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.number != 2 || field.wireType != 2)
            continue;
        uint64_t got = 0;
        protoFindVarint(field.data, field.size, 2, got);
        if (got != kind)
            continue;
        ProtoReader array(field);
        ProtoField entry;
        while (array.next(entry)) {
            if (entry.number != 3 || entry.wireType != 2 || out.size() >= kMaxMetadataBatch * 2)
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
                else if (part.number == 2 && part.wireType == 2 && part.size <= 512)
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
            out.emplace_back(uri, protoText(value));
        }
        if (array.failed())
            return false;
    }
    return !reader.failed();
}

bool parseTrackItem(const uint8_t* data, size_t size, CatalogItem& out)
{
    out = CatalogItem();
    out.type = "track";
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        readGidAndName(field, "track", out);
        if (field.number == 3 && field.wireType == 2) {
            CatalogItem album;
            if (readAlbum(field.data, field.size, album, nullptr)) {
                out.album = album.title;
                out.albumUri = album.uri;
                out.covers = album.covers;
            }
        } else if (field.number == 4 && field.wireType == 2)
            readArtistRef(field, out);
        else if (field.number == 7 && field.wireType == 0)
            out.durationMs = signedValue(field.value);
    }
    if (reader.failed())
        return false;
    if (out.durationMs < 0)
        out.durationMs = 0;
    return !out.uri.empty() && !out.title.empty();
}

bool parseAlbumInfo(const uint8_t* data, size_t size, AlbumInfo& out)
{
    out = AlbumInfo();
    return readAlbum(data, size, out.album, &out.tracks);
}

bool parseArtistInfo(const uint8_t* data, size_t size, const std::string& country, ArtistInfo& out)
{
    out = ArtistInfo();
    if (!readArtist(data, size, out.artist))
        return false;
    std::vector<CatalogItem> firstTop;
    bool matched = false;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        if (field.wireType != 2)
            continue;
        if (field.number == 4) {
            std::string listCountry;
            std::vector<CatalogItem> tracks;
            ProtoReader top(field);
            ProtoField part;
            while (top.next(part)) {
                if (part.number == 1 && part.wireType == 2)
                    listCountry = protoText(part);
                else if (part.number == 2 && part.wireType == 2 && tracks.size() < kMaxArtistGroup) {
                    CatalogItem track;
                    parseTrackItem(part.data, part.size, track);
                    if (!track.uri.empty())
                        tracks.push_back(track);
                }
            }
            if (top.failed())
                return false;
            if (!matched && !country.empty() && listCountry == country) {
                out.topTracks = tracks;
                matched = true;
            } else if (firstTop.empty())
                firstTop = tracks;
        } else if (field.number == 5)
            readAlbumGroup(field, out.albums);
        else if (field.number == 6)
            readAlbumGroup(field, out.singles);
        else if (field.number == 15 && out.related.size() < kMaxArtistGroup) {
            CatalogItem related;
            if (readArtist(field.data, field.size, related))
                out.related.push_back(related);
        }
    }
    if (reader.failed())
        return false;
    if (!matched)
        out.topTracks = firstTop;
    return true;
}

bool parseEpisodeItem(const uint8_t* data, size_t size, CatalogItem& out)
{
    out = CatalogItem();
    out.type = "episode";
    out.playable = false;
    std::vector<Image> images;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        readGidAndName(field, "episode", out);
        if (field.number == 7 && field.wireType == 0)
            out.durationMs = signedValue(field.value);
        else if (field.number == 64 && field.wireType == 2)
            out.description = capped(field);
        else if (field.number == 66 && field.wireType == 2)
            readYear(field, &out.date);
        else if (field.number == 68 && field.wireType == 2)
            readImageGroup(field, images);
    }
    if (reader.failed())
        return false;
    if (out.durationMs < 0)
        out.durationMs = 0;
    out.covers = pickCovers(images);
    return !out.uri.empty();
}

bool parseShowInfo(const uint8_t* data, size_t size, ShowInfo& out)
{
    out = ShowInfo();
    out.show.type = "show";
    std::vector<Image> images;
    ProtoReader reader(data, size);
    ProtoField field;
    while (reader.next(field)) {
        readGidAndName(field, "show", out.show);
        if (field.number == 64 && field.wireType == 2)
            out.show.description = capped(field);
        else if (field.number == 66 && field.wireType == 2)
            out.show.subtitle = capped(field);
        else if (field.number == 69 && field.wireType == 2)
            readImageGroup(field, images);
        else if (field.number == 70 && field.wireType == 2 && out.episodes.size() < kMaxShowEpisodes) {
            CatalogItem episode;
            if (parseEpisodeItem(field.data, field.size, episode))
                out.episodes.push_back(episode);
        }
    }
    if (reader.failed())
        return false;
    out.show.covers = pickCovers(images);
    return !out.show.uri.empty();
}

std::string radioPlaylistUri(const JsonValue& value)
{
    static const std::string prefix = "spotify:playlist:";
    if (value.isString()) {
        const std::string& text = value.string();
        return text.compare(0, prefix.size(), prefix) == 0 && uriKind(text) == "playlist" ? text : std::string();
    }
    for (auto& item : value.items()) {
        auto found = radioPlaylistUri(item);
        if (!found.empty())
            return found;
    }
    for (auto& member : value.members()) {
        auto found = radioPlaylistUri(member.second);
        if (!found.empty())
            return found;
    }
    return { };
}

std::string searchContextUri(const std::string& query)
{
    std::string out = "spotify:search:";
    bool space = false;
    for (unsigned char c : query) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            space = true;
            continue;
        }
        if (space && out.size() > 15)
            out += '+';
        space = false;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.' || c == '_' || c == '~')
            out += static_cast<char>(c);
        else {
            char escaped[4];
            snprintf(escaped, sizeof(escaped), "%%%02X", c);
            out += escaped;
        }
    }
    return out;
}

std::string uriKind(const std::string& uri)
{
    if (uri.compare(0, 8, "spotify:") != 0)
        return { };
    size_t colon = uri.find(':', 8);
    if (colon == std::string::npos || colon == 8 || colon > 20)
        return { };
    if (uri.size() != colon + 1 + 22)
        return { };
    for (size_t i = colon + 1; i < uri.size(); ++i) {
        bool found = false;
        for (const char* d = kBase62Digits; *d; ++d)
            found = found || *d == uri[i];
        if (!found)
            return { };
    }
    return uri.substr(8, colon - 8);
}

} // namespace App
