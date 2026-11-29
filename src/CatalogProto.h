// The messages behind the page's library, browse and search: the playlist service's rootlist and
// playlists (playlist4, protobuf), the collection's pages (collection v2, protobuf), extended-metadata
// for albums, artists, shows and episodes as well as tracks, and the radio answer (JSON). Every
// parser walks the bytes with ProtoReader and caps what it keeps, so a hostile answer can't take the
// heap.
#pragma once

#include "Json.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace App {

// extended-metadata's kinds.
constexpr uint32_t kExtensionArtistV4 = 8;
constexpr uint32_t kExtensionAlbumV4 = 9;
constexpr uint32_t kExtensionShowV4 = 11;
constexpr uint32_t kExtensionEpisodeV4 = 12;

// What one parse keeps at most.
constexpr size_t kMaxListItems = 1000;
constexpr size_t kMaxAlbumTracks = 300;
constexpr size_t kMaxArtistGroup = 50;
constexpr size_t kMaxShowEpisodes = 500;
constexpr size_t kMaxText = 2048;

// The covers an entity has, as i.scdn.co urls: art nearest 300 px, thumb the smallest.
struct Covers {
    std::string art;
    std::string thumb;
};

// One row the page lists. type is "track", "album", "artist", "playlist", "folder", "show" or
// "episode"; the fields a type doesn't have stay empty.
struct CatalogItem {
    std::string type;
    std::string uri;
    std::string title;
    // A track's or album's artists, a playlist's owner, a show's publisher.
    std::string subtitle;
    std::string artistUri;
    std::string album;
    std::string albumUri;
    std::string albumType;
    std::string description;
    std::string date;
    Covers covers;
    int64_t durationMs { 0 };
    int64_t count { -1 };
    int year { 0 };
    int depth { 0 };
    bool liked { false };
    bool playable { true };
};

// The item as the page's JSON object, with the fields its type has.
void appendCatalogItem(std::string& out, const CatalogItem&);

std::string imageUrl(const uint8_t* fileId, size_t size);

// A playlist's or the rootlist's content (SelectedListContent). Items keep their order; a rootlist's
// items carry the meta items' names, owners, lengths and pictures.
struct PlaylistContent {
    std::string title;
    std::string description;
    std::string owner;
    Covers covers;
    int64_t length { -1 };
    // Where this page of contents starts, and whether more come after it.
    int64_t position { 0 };
    bool truncated { false };
    std::vector<CatalogItem> items;
};

bool parsePlaylistContent(const uint8_t* data, size_t size, PlaylistContent&);

// The rootlist's items turned into playlists and folders: "spotify:start-group:<id>:<name>" opens a
// folder, "spotify:end-group:<id>" closes it, and what is between goes one deeper. Anything else that
// isn't a playlist is left out.
std::vector<CatalogItem> flattenRootlist(const std::vector<CatalogItem>& items);

// collection v2: a PageRequest, and its PageResponse's items (removed ones left out).
std::vector<uint8_t> encodeCollectionPage(const std::string& userName, const std::string& set, const std::string& token, int limit);
struct CollectionPage {
    std::vector<std::string> uris;
    std::string nextToken;
};
bool parseCollectionPage(const uint8_t* data, size_t size, CollectionPage&);

// extended-metadata for a mix of kinds: each uri with the kind it's asked for.
std::vector<uint8_t> encodeMetadataRequest(const std::vector<std::pair<std::string, uint32_t>>& entities);
// Each entity of the kind that came back with status 200: its uri and its message's bytes.
bool parseMetadataEntities(const uint8_t* data, size_t size, uint32_t kind, std::vector<std::pair<std::string, std::string>>& out);

// The entities themselves (metadata.proto's Track, Album, Artist, Show, Episode).
bool parseTrackItem(const uint8_t* data, size_t size, CatalogItem&);

struct AlbumInfo {
    CatalogItem album;
    // The discs' tracks in order, with what ALBUM_V4 carries of each (often the uri alone).
    std::vector<CatalogItem> tracks;
};
bool parseAlbumInfo(const uint8_t* data, size_t size, AlbumInfo&);

struct ArtistInfo {
    CatalogItem artist;
    std::vector<CatalogItem> topTracks;
    std::vector<CatalogItem> albums;
    std::vector<CatalogItem> singles;
    std::vector<CatalogItem> related;
};
// country picks the top tracks list, the first one when none matches.
bool parseArtistInfo(const uint8_t* data, size_t size, const std::string& country, ArtistInfo&);

struct ShowInfo {
    CatalogItem show;
    std::vector<CatalogItem> episodes;
};
bool parseShowInfo(const uint8_t* data, size_t size, ShowInfo&);
bool parseEpisodeItem(const uint8_t* data, size_t size, CatalogItem&);

// The first "spotify:playlist:" uri anywhere in inspiredby-mix's JSON answer, empty when none.
std::string radioPlaylistUri(const JsonValue&);

// "spotify:search:" and the query with each run of spaces as one "+", other reserved characters
// percent-encoded.
std::string searchContextUri(const std::string& query);

// The uri's kind ("track", "album", ...) when it is "spotify:<kind>:<22 base62>", else empty.
std::string uriKind(const std::string& uri);

} // namespace App
