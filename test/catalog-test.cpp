// The catalog: every parser against invented messages built here from the field numbers, each one
// fuzzed, and Catalog's answers for every kind against a fake spclient that serves an invented
// library. Nothing in here was captured from the service, and no name in it is a real one.

#include "Catalog.h"
#include "CatalogProto.h"
#include "ConnectModel.h"
#include "ConnectProto.h"
#include "Json.h"
#include "Protobuf.h"
#include "check.h"
#include "fake/FakeClock.h"

#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace App;
namespace C = Biscotti::Connect;

namespace {

const std::string kUser = "testlistener";

std::vector<uint8_t> gid(int kind, int n)
{
    std::vector<uint8_t> out(16);
    for (int i = 0; i < 16; ++i)
        out[i] = static_cast<uint8_t>(kind * 31 + i * 13);
    out[0] = static_cast<uint8_t>(kind);
    out[1] = static_cast<uint8_t>(n >> 8);
    out[2] = static_cast<uint8_t>(n);
    return out;
}

std::string uriOf(const char* kind, int kindNumber, int n)
{
    auto id = gid(kindNumber, n);
    return uriFromGid(kind, id.data(), id.size());
}

enum { kTrack = 1, kAlbum = 2, kArtist = 3, kShow = 4, kEpisode = 5, kPlaylist = 6 };

std::string trackUri(int n) { return uriOf("track", kTrack, n); }
std::string albumUri(int n) { return uriOf("album", kAlbum, n); }
std::string artistUri(int n) { return uriOf("artist", kArtist, n); }
std::string showUri(int n) { return uriOf("show", kShow, n); }
std::string episodeUri(int n) { return uriOf("episode", kEpisode, n); }
std::string playlistUri(int n) { return uriOf("playlist", kPlaylist, n); }

std::string base62(const std::string& uri) { return uri.substr(uri.rfind(':') + 1); }

ProtoWriter image(int n, int sizeEnum, int width)
{
    std::vector<uint8_t> file(20, static_cast<uint8_t>(n));
    file[0] = static_cast<uint8_t>(sizeEnum);
    ProtoWriter out;
    out.bytes(1, file);
    out.varint(2, static_cast<uint64_t>(sizeEnum));
    if (width)
        out.varint(3, static_cast<uint64_t>(width) * 2);
    return out;
}

ProtoWriter imageGroup(int n)
{
    ProtoWriter group;
    group.message(1, image(n, 0, 300));
    group.message(1, image(n, 1, 64));
    group.message(1, image(n, 2, 640));
    return group;
}

ProtoWriter artistRef(int n)
{
    ProtoWriter out;
    out.bytes(1, gid(kArtist, n));
    out.string(2, "Made-up Artist " + std::to_string(n));
    return out;
}

ProtoWriter albumRef(int n)
{
    ProtoWriter out;
    out.bytes(1, gid(kAlbum, n));
    out.string(2, "Invented Album " + std::to_string(n));
    out.message(17, imageGroup(n));
    return out;
}

ProtoWriter trackMessage(int n)
{
    ProtoWriter out;
    out.bytes(1, gid(kTrack, n));
    out.string(2, "Pretend Song " + std::to_string(n));
    out.message(3, albumRef(n / 10));
    out.message(4, artistRef(n % 7));
    out.message(4, artistRef(n % 7 + 1));
    out.varint(7, static_cast<uint64_t>(180000 + n) * 2);
    return out;
}

ProtoWriter gidOnly(int kind, int n)
{
    ProtoWriter out;
    out.bytes(1, gid(kind, n));
    return out;
}

ProtoWriter albumMessage(int n)
{
    ProtoWriter out = albumRef(n);
    out.message(3, artistRef(n % 7));
    out.varint(4, n % 2 ? 2 : 1);
    ProtoWriter date;
    date.varint(1, 2011 * 2);
    date.varint(2, 4 * 2);
    date.varint(3, 9 * 2);
    out.message(6, date);
    ProtoWriter disc;
    disc.varint(1, 2);
    for (int t = 0; t < 10; ++t)
        disc.message(3, gidOnly(kTrack, n * 10 + t));
    out.message(11, disc);
    return out;
}

ProtoWriter artistMessage(int n)
{
    ProtoWriter out = artistRef(n);
    ProtoWriter elsewhere;
    elsewhere.string(1, "ZZ");
    elsewhere.message(2, gidOnly(kTrack, 999));
    out.message(4, elsewhere);
    ProtoWriter top;
    top.string(1, "XX");
    for (int t = 0; t < 12; ++t)
        top.message(2, gidOnly(kTrack, t));
    out.message(4, top);
    for (int a = 0; a < 3; ++a) {
        ProtoWriter group;
        group.message(1, gidOnly(kAlbum, a));
        out.message(5, group);
    }
    ProtoWriter single;
    single.message(1, gidOnly(kAlbum, 5));
    out.message(6, single);
    out.message(15, artistRef(n + 1));
    out.message(15, artistRef(n + 2));
    out.message(17, imageGroup(40 + n));
    return out;
}

ProtoWriter episodeMessage(int n)
{
    ProtoWriter out;
    out.bytes(1, gid(kEpisode, n));
    out.string(2, "Imaginary Episode " + std::to_string(n));
    out.varint(7, 1800000 * 2);
    ProtoWriter date;
    date.varint(1, 2024 * 2);
    date.varint(2, 1 * 2);
    date.varint(3, 15 * 2);
    out.message(66, date);
    out.message(68, imageGroup(60 + n));
    return out;
}

ProtoWriter showMessage(int n)
{
    ProtoWriter out;
    out.bytes(1, gid(kShow, n));
    out.string(2, "Fictional Show " + std::to_string(n));
    out.string(64, "A show that doesn't exist.");
    out.string(66, "Nobody Media");
    out.message(69, imageGroup(70 + n));
    for (int e = 0; e < 3; ++e)
        out.message(70, gidOnly(kEpisode, n * 10 + e));
    return out;
}

// One extended-metadata answer: an array per kind, each entity with status 200.
std::string metadataAnswer(const std::vector<std::pair<std::string, uint32_t>>& asked)
{
    std::map<uint32_t, ProtoWriter> arrays;
    for (auto& entity : asked) {
        std::string kind = uriKind(entity.first);
        ProtoWriter message;
        static std::map<std::string, int> numbers = [] {
            std::map<std::string, int> out;
            for (int i = 0; i < 2000; ++i) {
                for (auto* make : { trackUri, albumUri, artistUri, showUri, episodeUri })
                    out[make(i)] = i;
            }
            return out;
        }();
        auto found = numbers.find(entity.first);
        if (found == numbers.end())
            continue;
        int n = found->second;
        if (kind == "track")
            message = trackMessage(n);
        else if (kind == "album")
            message = albumMessage(n);
        else if (kind == "artist")
            message = artistMessage(n);
        else if (kind == "show")
            message = showMessage(n);
        else
            message = episodeMessage(n);
        ProtoWriter header;
        header.varint(1, 200);
        ProtoWriter any;
        any.string(1, "type.googleapis.com/spotify.metadata.Thing");
        any.bytes(2, message.data());
        ProtoWriter data;
        data.message(1, header);
        data.string(2, entity.first);
        data.message(3, any);
        if (!arrays.count(entity.second))
            arrays[entity.second].varint(2, entity.second);
        arrays[entity.second].message(3, data);
    }
    ProtoWriter out;
    for (auto& array : arrays)
        out.message(2, array.second);
    return std::string(out.data().begin(), out.data().end());
}

std::vector<std::pair<std::string, uint32_t>> metadataAsked(const std::string& body)
{
    std::vector<std::pair<std::string, uint32_t>> out;
    ProtoReader reader(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    ProtoField field;
    while (reader.next(field)) {
        if (field.number != 2)
            continue;
        ProtoField uri, query;
        uint64_t kind = 0;
        if (protoFindBytes(field.data, field.size, 1, uri) && protoFindBytes(field.data, field.size, 2, query))
            protoFindVarint(query.data, query.size, 1, kind);
        out.emplace_back(protoText(uri), static_cast<uint32_t>(kind));
    }
    return out;
}

std::string contextAnswer(const std::string& uri, int first, int count, const std::string& next)
{
    std::string out = "{\"uri\":\"" + uri + "\",\"pages\":[{\"tracks\":[";
    for (int i = 0; i < count; ++i) {
        if (i)
            out += ',';
        out += "{\"uri\":\"" + trackUri(first + i) + "\",\"uid\":\"u" + std::to_string(first + i) + "\"}";
    }
    out += "]";
    if (!next.empty())
        out += ",\"next_page_url\":\"" + next + "\"";
    out += "}]}";
    return out;
}

ProtoWriter listAttributes(const std::string& name, int picture)
{
    ProtoWriter out;
    out.string(1, name);
    out.string(2, "Words about " + name);
    std::vector<uint8_t> file(20, static_cast<uint8_t>(picture));
    out.bytes(3, file);
    return out;
}

std::string rootlistAnswer(int length = -1)
{
    std::vector<std::string> uris = {
        playlistUri(1),
        "spotify:start-group:abc:Road%20Trips",
        playlistUri(2),
        "spotify:start-group:def:Nested+One",
        playlistUri(3),
        "spotify:end-group:def",
        "spotify:end-group:abc",
        playlistUri(4),
        "spotify:local:not:a:playlist",
    };
    ProtoWriter contents;
    contents.varint(1, 0);
    contents.varint(2, 0);
    for (auto& uri : uris) {
        ProtoWriter item;
        item.string(1, uri);
        contents.message(3, item);
    }
    for (size_t i = 0; i < uris.size(); ++i) {
        ProtoWriter meta;
        meta.message(2, listAttributes("Pretend List " + std::to_string(i), static_cast<int>(i)));
        meta.varint(3, 20 + i);
        meta.string(5, "someowner");
        contents.message(4, meta);
    }
    ProtoWriter out;
    out.varint(2, length >= 0 ? static_cast<uint64_t>(length) : uris.size());
    out.message(5, contents);
    return std::string(out.data().begin(), out.data().end());
}

std::string playlistAnswer(int n)
{
    ProtoWriter contents;
    contents.varint(1, 0);
    contents.varint(2, 0);
    for (int i = 0; i < 75; ++i) {
        ProtoWriter item;
        item.string(1, trackUri(100 + i));
        contents.message(3, item);
    }
    ProtoWriter episode;
    episode.string(1, episodeUri(10));
    contents.message(3, episode);
    ProtoWriter local;
    local.string(1, "spotify:local:a:b:c:1");
    contents.message(3, local);
    ProtoWriter out;
    out.varint(2, 77);
    out.message(3, listAttributes("Invented Playlist " + std::to_string(n), 9));
    out.message(5, contents);
    out.string(16, "listowner");
    return std::string(out.data().begin(), out.data().end());
}

std::string playlistPiece(int from, int count, int length, bool truncated, int firstTrack = -1)
{
    ProtoWriter contents;
    contents.varint(1, static_cast<uint64_t>(from));
    contents.varint(2, truncated ? 1 : 0);
    for (int i = from; i < from + count; ++i) {
        ProtoWriter item;
        item.string(1, trackUri(i == from && firstTrack >= 0 ? firstTrack : 100 + i));
        contents.message(3, item);
    }
    ProtoWriter out;
    out.varint(2, static_cast<uint64_t>(length));
    out.message(3, listAttributes("Invented Big Playlist", 9));
    out.message(5, contents);
    out.string(16, "listowner");
    return std::string(out.data().begin(), out.data().end());
}

std::string collectionAnswer(const std::string& set, const std::string& token)
{
    ProtoWriter out;
    auto item = [&out](const std::string& uri, bool removed) {
        ProtoWriter entry;
        entry.string(1, uri);
        entry.varint(2, 1700000000);
        if (removed)
            entry.varint(3, 1);
        out.message(1, entry);
    };
    if (set == "collection") {
        // Tracks and albums share the set; two pages.
        int base = token.empty() ? 0 : 40;
        for (int i = 0; i < 40; ++i)
            item(i % 2 ? albumUri(base + i) : trackUri(base + i), false);
        item(albumUri(500), true);
        if (token.empty())
            out.string(2, "next-token");
    } else if (set == "artist") {
        for (int i = 0; i < 8; ++i)
            item(artistUri(i), false);
    } else if (set == "show") {
        for (int i = 0; i < 2; ++i)
            item(showUri(i), false);
    }
    return std::string(out.data().begin(), out.data().end());
}

// spclient as a function of the request, with an override of the status per path prefix.
class FakeSpclient : public HttpClient {
public:
    std::map<std::string, int> statusFor;
    int containsCalls { 0 };
    int metadataFailures { 0 };
    // Metadata answers that pass before every later one fails; -1 never fails.
    int metadataPasses { -1 };
    // The rootlist's length, so it pages on; -1 is the rows it has.
    int rootlistLength { -1 };
    // A later piece of the big playlist whose first song is the playlist's first song.
    bool repeatFirstSong { false };
    std::vector<HttpClientRequest> requests;

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        requests.push_back(request);
        response = HttpClientResponse();
        if (request.url.compare(0, 24, "https://apresolve.spotif") == 0) {
            response.status = 200;
            response.body = "{\"dealer\":[\"dealer.test:443\"],\"spclient\":[\"spclient.test:443\"]}";
            return true;
        }
        const std::string prefix = "https://spclient.test:443";
        if (request.url.compare(0, prefix.size(), prefix) != 0) {
            response.error = "no such host";
            return false;
        }
        std::string path = request.url.substr(prefix.size());
        for (auto& rule : statusFor) {
            if (path.compare(0, rule.first.size(), rule.first) == 0) {
                if (rule.second == 0) {
                    response.error = "timed out";
                    return false;
                }
                response.status = rule.second;
                return true;
            }
        }
        response.status = 200;
        if (path == "/extended-metadata/v0/extended-metadata" && metadataFailures > 0) {
            --metadataFailures;
            response.status = 500;
            return true;
        }
        if (path == "/extended-metadata/v0/extended-metadata" && metadataPasses >= 0) {
            if (metadataPasses == 0) {
                response.status = 500;
                return true;
            }
            --metadataPasses;
        }
        if (path.compare(0, 22, "/playlist/v2/playlist/") == 0 && path.find(base62(playlistUri(9))) != std::string::npos) {
            size_t at = path.find("from=");
            int from = at == std::string::npos ? 0 : atoi(path.c_str() + at + 5);
            response.body = from == 0 ? playlistPiece(0, 100, 150, true) : playlistPiece(from, 50, 150, false, repeatFirstSong ? 100 : -1);
            return true;
        }
        if (path == "/context-resolve/v1/spotify:user:" + kUser + ":collection")
            response.body = contextAnswer("spotify:user:" + kUser + ":collection", 0, 40, "hm://liked/2");
        else if (path == "/liked/2")
            response.body = contextAnswer("", 40, 20, "");
        else if (path.compare(0, 34, "/context-resolve/v1/spotify:search") == 0)
            response.body = contextAnswer("x", 300, 30, "");
        else if (path == "/extended-metadata/v0/extended-metadata")
            response.body = metadataAnswer(metadataAsked(request.body));
        else if (path == "/collection/v2/paging") {
            ProtoField set, token;
            auto data = reinterpret_cast<const uint8_t*>(request.body.data());
            protoFindBytes(data, request.body.size(), 2, set);
            bool hasToken = protoFindBytes(data, request.body.size(), 3, token);
            response.body = collectionAnswer(protoText(set), hasToken ? protoText(token) : std::string());
        } else if (path == "/collection/v2/contains") {
            ++containsCalls;
            ProtoWriter out;
            ProtoReader reader(reinterpret_cast<const uint8_t*>(request.body.data()), request.body.size());
            ProtoField field;
            int i = 0;
            while (reader.next(field))
                if (field.number == 3)
                    out.varint(1, (i++ % 2) == 0);
            response.body.assign(out.data().begin(), out.data().end());
        } else if (path.compare(0, 18 + kUser.size(), "/playlist/v2/user/" + kUser) == 0)
            response.body = rootlistAnswer(rootlistLength);
        else if (path == "/playlist/v2/playlist/" + base62(playlistUri(7)))
            response.body = playlistAnswer(7);
        else if (path.compare(0, 36, "/inspiredby-mix/v2/seed_to_playlist/") == 0)
            response.body = "{\"mediaItems\":[{\"uri\":\"" + playlistUri(8) + "\"}]}";
        else
            response.status = 404;
        return true;
    }
};

struct Harness {
    FakeSpclient http;
    FakeClock clock;
    ServiceResolver resolver { http };
    Spclient spclient { http, resolver, [](std::string& token, bool) {
                           token = "test-token-not-real";
                           return TokenProvider::Result::Ok;
                       } };
    std::vector<std::string> logs;
    CatalogItem playing;
    bool webApi { false };
    Catalog catalog { spclient, clock, makeHooks() };

    Catalog::Hooks makeHooks()
    {
        Catalog::Hooks hooks;
        hooks.userName = [] { return kUser; };
        hooks.country = [] { return std::string("XX"); };
        hooks.nowPlaying = [this] { return playing; };
        hooks.webApi = webApi;
        hooks.log = [this](const std::string& line) { logs.push_back(line); };
        return hooks;
    }

    JsonValue ask(const char* kind, const std::string& uri = { }, const std::string& query = { }, int64_t offset = 0)
    {
        C::CatalogRequest request;
        request.kind = kind;
        request.uri = uri;
        request.query = query;
        request.offset = offset;
        std::string json = catalog.run(7, request);
        JsonValue root;
        std::string error;
        if (!parseJson(json, root, { }, &error))
            check(false, "the catalog event is JSON", error);
        return root;
    }
};

void testRefusals()
{
    C::CatalogRequest request;
    request.kind = "liked";
    check(C::catalogRefusal(request).empty(), "liked needs nothing");
    request.kind = "nonsense";
    check(!C::catalogRefusal(request).empty(), "an unknown kind is refused");
    request.kind = "album";
    check(!C::catalogRefusal(request).empty(), "album with no uri is refused");
    request.uri = "https://example.com";
    check(!C::catalogRefusal(request).empty(), "album with a url that isn't a uri is refused");
    request.uri = albumUri(1);
    check(C::catalogRefusal(request).empty(), "album with a uri is taken");
    request.kind = "search";
    request.query = "";
    check(!C::catalogRefusal(request).empty(), "an empty search is refused");
    request.query = std::string(101, 'a');
    check(!C::catalogRefusal(request).empty(), "a 101-character search is refused");
    request.query = "ok";
    request.offset = -1;
    check(!C::catalogRefusal(request).empty(), "a negative offset is refused");
    C::CommandRequest play;
    play.command = C::Command::PlayContext;
    play.text = albumUri(1);
    check(C::refusal(play).empty(), "playContext with a context and no track is taken");
    play.track = "nope";
    check(!C::refusal(play).empty(), "playContext with a track that isn't a uri is refused");
    C::CommandRequest queue;
    queue.command = C::Command::AddToQueue;
    check(!C::refusal(queue).empty(), "addToQueue with nothing is refused");
}

void testParsers()
{
    CatalogItem track;
    auto bytes = trackMessage(12).data();
    check(parseTrackItem(bytes.data(), bytes.size(), track), "a Track parses");
    check(track.uri == trackUri(12) && track.title == "Pretend Song 12", "the track's uri and title");
    check(track.subtitle == "Made-up Artist 5, Made-up Artist 6" && track.artistUri == artistUri(5), "the track's artists");
    check(track.albumUri == albumUri(1) && track.album == "Invented Album 1", "the track's album");
    check(track.durationMs == 180012, "the track's length", std::to_string(track.durationMs));
    check(track.covers.thumb.find("i.scdn.co/image/01") != std::string::npos, "the thumb is the 64 px cover", track.covers.thumb);
    check(track.covers.art.find("i.scdn.co/image/00") != std::string::npos, "the art is the 300 px cover", track.covers.art);

    AlbumInfo album;
    bytes = albumMessage(3).data();
    check(parseAlbumInfo(bytes.data(), bytes.size(), album), "an Album parses");
    check(album.album.title == "Invented Album 3" && album.album.year == 2011 && album.album.albumType == "single", "the album's title, year and type");
    check(album.album.date == "2011-04-09", "the album's date", album.album.date);
    check(album.tracks.size() == 10 && album.tracks[0].uri == trackUri(30) && album.tracks[0].albumUri == albumUri(3), "the album's tracks from its disc");

    ArtistInfo artist;
    bytes = artistMessage(2).data();
    check(parseArtistInfo(bytes.data(), bytes.size(), "XX", artist), "an Artist parses");
    check(artist.artist.title == "Made-up Artist 2" && !artist.artist.covers.art.empty(), "the artist's name and portrait");
    check(artist.topTracks.size() == 12 && artist.topTracks[0].uri == trackUri(0), "the country's top tracks are picked");
    check(artist.albums.size() == 3 && artist.singles.size() == 1 && artist.related.size() == 2, "albums, singles and related");
    ArtistInfo other;
    check(parseArtistInfo(bytes.data(), bytes.size(), "QQ", other) && other.topTracks.size() == 1, "no country match takes the first list");

    ShowInfo show;
    bytes = showMessage(1).data();
    check(parseShowInfo(bytes.data(), bytes.size(), show), "a Show parses");
    check(show.show.title == "Fictional Show 1" && show.show.subtitle == "Nobody Media" && show.episodes.size() == 3, "the show's name, publisher, episodes");
    CatalogItem episode;
    bytes = episodeMessage(4).data();
    check(parseEpisodeItem(bytes.data(), bytes.size(), episode) && episode.date == "2024-01-15" && !episode.playable, "an Episode parses, unplayable");

    PlaylistContent root;
    std::string rootlist = rootlistAnswer();
    check(parsePlaylistContent(reinterpret_cast<const uint8_t*>(rootlist.data()), rootlist.size(), root), "a rootlist parses");
    check(root.items.size() == 9 && root.items[0].title == "Pretend List 0" && root.items[0].subtitle == "someowner" && root.items[0].count == 20,
        "the rootlist's meta items line up");
    auto flat = flattenRootlist(root.items);
    check(flat.size() == 6, "the flattened rootlist has 4 playlists and 2 folders", std::to_string(flat.size()));
    if (flat.size() == 6) {
        check(flat[1].type == "folder" && flat[1].title == "Road Trips" && flat[1].count == 2 && flat[1].depth == 0, "the outer folder");
        check(flat[3].type == "folder" && flat[3].title == "Nested One" && flat[3].depth == 1 && flat[3].count == 1, "the inner folder");
        check(flat[4].depth == 2 && flat[5].depth == 0 && flat[5].uri == playlistUri(4), "depths after the folders close");
    }
    std::vector<CatalogItem> unbalanced(3);
    unbalanced[0].uri = "spotify:end-group:x";
    unbalanced[1].uri = "spotify:start-group:y";
    unbalanced[2].uri = playlistUri(1);
    check(flattenRootlist(unbalanced).size() == 2, "a stray end-group and an unclosed folder are taken in stride");

    PlaylistContent list;
    std::string playlist = playlistAnswer(7);
    check(parsePlaylistContent(reinterpret_cast<const uint8_t*>(playlist.data()), playlist.size(), list), "a playlist parses");
    check(list.title == "Invented Playlist 7" && list.owner == "listowner" && list.length == 77 && list.items.size() == 77, "the playlist's header and items");

    CollectionPage page;
    std::string collection = collectionAnswer("collection", "");
    check(parseCollectionPage(reinterpret_cast<const uint8_t*>(collection.data()), collection.size(), page), "a collection page parses");
    check(page.uris.size() == 40 && page.nextToken == "next-token", "removed items are left out and the token kept");
    auto request = encodeCollectionPage(kUser, "artist", "tok", 300);
    ProtoField set;
    check(protoFindBytes(request.data(), request.size(), 2, set) && protoText(set) == "artist", "the page request names its set");

    std::vector<std::pair<std::string, std::string>> entities;
    std::string answer = metadataAnswer({ { albumUri(1), kExtensionAlbumV4 }, { trackUri(1), kExtensionTrackV4 } });
    check(parseMetadataEntities(reinterpret_cast<const uint8_t*>(answer.data()), answer.size(), kExtensionAlbumV4, entities) && entities.size() == 1
            && entities[0].first == albumUri(1),
        "extended-metadata entities by kind");
    std::vector<uint8_t> showRequest = encodeMetadataRequest({ { showUri(1), kExtensionShowV4 } });
    auto asked = metadataAsked(std::string(showRequest.begin(), showRequest.end()));
    check(asked.size() == 1 && asked[0].second == kExtensionShowV4, "the metadata request carries the kind");

    JsonValue radio;
    parseJson("{\"a\":[1,{\"b\":\"spotify:playlist:short\"},{\"uri\":\"" + playlistUri(8) + "\"}]}", radio);
    check(radioPlaylistUri(radio) == playlistUri(8), "radio finds the first whole playlist uri");

    check(searchContextUri("  lo fi  beats&more ") == "spotify:search:lo+fi+beats%26more", "the search uri", searchContextUri("  lo fi  beats&more "));
    check(searchContextUri("caf\xc3\xa9") == "spotify:search:caf%C3%A9", "the search uri encodes UTF-8");
    check(uriKind(albumUri(1)) == "album" && uriKind("spotify:album:short").empty() && uriKind("http://x").empty(), "uriKind");

    for (const char* type : { "track", "album", "artist", "playlist", "folder", "show", "episode" }) {
        CatalogItem item = track;
        item.type = type;
        item.title = "quote \" and \\ and \n";
        std::string out;
        appendCatalogItem(out, item);
        JsonValue value;
        check(parseJson(out, value) && value["type"].string() == type && value["title"].string() == item.title,
            (std::string("a ") + type + " row is JSON").c_str());
    }
}

void fuzz(const char* name, const std::string& seed, const std::function<void(const uint8_t*, size_t)>& parse, int rounds)
{
    std::mt19937 random(1234);
    for (int round = 0; round < rounds; ++round) {
        std::string data = seed;
        int mutations = 1 + static_cast<int>(random() % 8);
        for (int m = 0; m < mutations && !data.empty(); ++m) {
            size_t at = random() % data.size();
            switch (random() % 4) {
            case 0: data[at] = static_cast<char>(random()); break;
            case 1: data.resize(at); break;
            case 2: data.insert(at, 1, static_cast<char>(random())); break;
            default: data[at] ^= static_cast<char>(1 << (random() % 8)); break;
            }
        }
        if (round % 50 == 0) {
            data.resize(random() % 300);
            for (auto& c : data)
                c = static_cast<char>(random());
        }
        parse(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    }
    check(true, (std::string("fuzzed ") + name + " for " + std::to_string(rounds) + " rounds").c_str());
}

void testFuzz()
{
    int rounds = 3000;
    if (const char* text = getenv("FUZZ_ROUNDS"))
        rounds = atoi(text);
    auto s = [](const ProtoWriter& writer) { return std::string(writer.data().begin(), writer.data().end()); };
    fuzz("Track", s(trackMessage(3)), [](const uint8_t* d, size_t n) { CatalogItem i; parseTrackItem(d, n, i); }, rounds);
    fuzz("Album", s(albumMessage(3)), [](const uint8_t* d, size_t n) {
        AlbumInfo a;
        parseAlbumInfo(d, n, a);
        if (a.tracks.size() > kMaxAlbumTracks)
            check(false, "an album keeps at most kMaxAlbumTracks");
    }, rounds);
    fuzz("Artist", s(artistMessage(3)), [](const uint8_t* d, size_t n) { ArtistInfo a; parseArtistInfo(d, n, "XX", a); }, rounds);
    fuzz("Show", s(showMessage(1)), [](const uint8_t* d, size_t n) { ShowInfo a; parseShowInfo(d, n, a); }, rounds);
    fuzz("Episode", s(episodeMessage(1)), [](const uint8_t* d, size_t n) { CatalogItem i; parseEpisodeItem(d, n, i); }, rounds);
    fuzz("rootlist", rootlistAnswer(), [](const uint8_t* d, size_t n) {
        PlaylistContent c;
        if (parsePlaylistContent(d, n, c))
            flattenRootlist(c.items);
    }, rounds);
    fuzz("playlist", playlistAnswer(1), [](const uint8_t* d, size_t n) { PlaylistContent c; parsePlaylistContent(d, n, c); }, rounds);
    fuzz("collection page", collectionAnswer("collection", ""), [](const uint8_t* d, size_t n) { CollectionPage p; parseCollectionPage(d, n, p); }, rounds);
    std::string answer = metadataAnswer({ { albumUri(1), kExtensionAlbumV4 }, { trackUri(1), kExtensionTrackV4 }, { showUri(0), kExtensionShowV4 } });
    fuzz("extended-metadata", answer, [](const uint8_t* d, size_t n) {
        std::vector<std::pair<std::string, std::string>> e;
        parseMetadataEntities(d, n, kExtensionTrackV4, e);
    }, rounds);
    fuzz("radio JSON", "{\"mediaItems\":[{\"uri\":\"" + playlistUri(8) + "\"}]}", [](const uint8_t* d, size_t n) {
        JsonValue v;
        if (parseJson(std::string(reinterpret_cast<const char*>(d), n), v))
            radioPlaylistUri(v);
    }, rounds);
}

void testCatalog()
{
    Harness h;

    auto liked = h.ask("liked");
    const JsonValue& data = liked["data"];
    check(liked["ok"].boolean() && liked["id"].integer() == 7 && liked["kind"].string() == "liked", "liked answers");
    check(data["items"].items().size() == 50 && data["next"].integer() == 50, "liked's first page has 50 and points at 50",
        std::to_string(data["items"].items().size()));
    check(data["contextUri"].string() == "spotify:user:" + kUser + ":collection", "liked plays as the collection context");
    check(data["items"].items()[0]["liked"].boolean() && data["items"].items()[0]["title"].string() == "Pretend Song 0", "liked rows are liked and named");
    auto second = h.ask("liked", { }, { }, 50);
    check(second["data"]["items"].items().size() == 10 && second["data"]["next"].isNull() && second["data"]["total"].integer() == 60,
        "liked's second page ends the list", std::to_string(second["data"]["items"].items().size()));

    auto albums = h.ask("albums");
    check(albums["ok"].boolean() && albums["data"]["items"].items().size() == 40, "saved albums are the album uris of both pages",
        std::to_string(albums["data"]["items"].items().size()));
    check(albums["data"]["items"].items()[0]["type"].string() == "album" && albums["data"]["items"].items()[0]["year"].integer() == 2011, "album rows");
    auto artists = h.ask("artists");
    check(artists["data"]["items"].items().size() == 8 && artists["data"]["items"].items()[0]["type"].string() == "artist", "followed artists");
    auto shows = h.ask("shows");
    check(shows["data"]["items"].items().size() == 2 && shows["data"]["items"].items()[0]["publisher"].string() == "Nobody Media", "saved shows");

    auto playlists = h.ask("playlists");
    check(playlists["ok"].boolean() && playlists["data"]["items"].items().size() == 6, "the rootlist answers with folders");
    check(playlists["data"]["items"].items()[1]["type"].string() == "folder", "a folder row");

    auto playlist = h.ask("playlist", playlistUri(7));
    check(playlist["ok"].boolean() && playlist["data"]["header"]["title"].string() == "Invented Playlist 7", "a playlist's header");
    check(playlist["data"]["items"].items().size() == 50 && playlist["data"]["next"].integer() == 50 && playlist["data"]["contextUri"].string() == playlistUri(7),
        "a playlist's first page");
    check(playlist["data"]["items"].items()[0]["liked"].boolean() && !playlist["data"]["items"].items()[1]["liked"].boolean(), "hearts from contains");
    auto rest = h.ask("playlist", playlistUri(7), { }, 50);
    check(rest["data"]["items"].items().size() == 26 && rest["data"]["next"].isNull(), "a playlist's last page has the tracks and the episode",
        std::to_string(rest["data"]["items"].items().size()));

    auto album = h.ask("album", albumUri(4));
    check(album["ok"].boolean() && album["data"]["header"]["title"].string() == "Invented Album 4" && album["data"]["items"].items().size() == 10,
        "an album's header and all its tracks");
    check(album["data"]["items"].items()[0]["title"].string() == "Pretend Song 40", "the album's tracks get their names from TRACK_V4");
    check(album["data"]["header"]["liked"].boolean(), "the album's heart");

    auto artist = h.ask("artist", artistUri(2));
    check(artist["ok"].boolean() && artist["data"]["topTracks"].items().size() == 10, "an artist's ten top tracks",
        std::to_string(artist["data"]["topTracks"].items().size()));
    check(artist["data"]["albums"].items().size() == 3 && artist["data"]["albums"].items()[0]["title"].string() == "Invented Album 0", "an artist's albums named");
    check(artist["data"]["related"].items().size() == 2 && artist["data"]["contextUri"].string() == artistUri(2), "related and the context");

    auto show = h.ask("show", showUri(1));
    check(show["ok"].boolean() && show["data"]["items"].items().size() == 3 && show["data"]["items"].items()[0]["type"].string() == "episode",
        "a show's episodes");

    auto search = h.ask("search", { }, "pretend song");
    check(search["ok"].boolean() && search["data"]["tracks"].items().size() == 30, "search's tracks");
    check(search["data"]["albums"].items().size() == 3 && search["data"]["artists"].items().size() >= 2, "search's albums and artists come from its tracks");
    check(search["data"]["contextUri"].string() == "spotify:search:pretend+song", "search plays as its context");
    check(search["data"]["unavailable"].isNull() && search["data"]["webApi"].isNull(), "with the Web API off search marks nothing");

    auto browse = h.ask("browse");
    check(browse["ok"].boolean() && browse["data"]["shelves"].items().size() == 3, "browse without a track has three shelves",
        std::to_string(browse["data"]["shelves"].items().size()));
    h.playing.uri = trackUri(5);
    h.playing.title = "Pretend Song 5";
    browse = h.ask("browse");
    check(browse["data"]["shelves"].items().size() == 4 && browse["data"]["shelves"].items()[0]["id"].string() == "radio", "a radio shelf while a track is on");

    check(browse["data"]["unavailable"].isNull() && browse["data"]["webApi"].isNull(), "with the Web API off browse marks nothing");

    // A second catalog on the same fake server, with the Web API on.
    h.webApi = true;
    Catalog onCatalog { h.spclient, h.clock, h.makeHooks() };
    h.webApi = false;
    auto ask = [&](const char* kind, const std::string& query) {
        C::CatalogRequest request;
        request.kind = kind;
        request.query = query;
        JsonValue root;
        parseJson(onCatalog.run(8, request), root, { }, nullptr);
        return root;
    };
    auto onSearch = ask("search", "pretend song");
    check(onSearch["data"]["webApi"].boolean() && onSearch["data"]["unavailable"].items().size() == 2, "with the Web API on search marks playlists and shows");
    auto onBrowse = ask("browse", "");
    check(onBrowse["data"]["webApi"].boolean() && onBrowse["data"]["unavailable"].items().size() == 3, "with the Web API on browse marks its three parts");

    auto radio = h.ask("radio", trackUri(5));
    check(radio["ok"].boolean() && radio["data"]["uri"].string() == playlistUri(8), "radio answers a playlist");

    auto missing = h.ask("playlist", playlistUri(99));
    check(!missing["ok"].boolean() && missing["status"].integer() == 404 && missing["error"].string() == "That isn't there anymore", "a missing playlist");
    h.http.statusFor["/collection/v2/paging"] = 403;
    auto refused = h.ask("artists");
    check(!refused["ok"].boolean() && refused["unavailable"].boolean() && refused["data"].isNull(), "403 is unavailable");
    h.http.statusFor["/playlist/v2/user"] = 0;
    auto down = h.ask("playlists");
    check(!down["ok"].boolean() && down["status"].integer() == 0 && down["error"].string() == "Can't reach Spotify right now", "no answer");
    h.http.statusFor.clear();

    check(h.catalog.cachedLists() <= kCatalogListCache, "the list cache stays at its cap");
    for (int i = 0; i < 30; ++i)
        h.ask("search", { }, "query " + std::to_string(i));
    check(h.catalog.cachedLists() <= kCatalogListCache, "the list cache stays at its cap after 30 searches");
    check(h.catalog.cachedItems() <= kCatalogItemCache, "the item cache stays at its cap");

    bool clean = true;
    for (auto& line : h.logs) {
        if (line.find(kUser) != std::string::npos || line.find("spotify:") != std::string::npos || line.find("test-token") != std::string::npos
            || line.find("Pretend") != std::string::npos || line.find("query") != std::string::npos)
            clean = false;
    }
    check(clean && !h.logs.empty(), "logs: no account, uri, token, name or query in any line");
    bool perRequest = false;
    for (auto& line : h.logs)
        perRequest = perRequest || (line.find("catalog: extended-metadata 200, ") == 0 && line.find(" ms") != std::string::npos);
    check(perRequest, "a log line per request with its status, bytes and ms");
}

void testCatalogFailures()
{
    {
        Harness h;
        h.http.metadataFailures = 1;
        auto liked = h.ask("liked");
        check(liked["ok"].boolean() && liked["data"]["items"].items().size() == 50, "a metadata batch that fails once is retried and the page is full");
        h.http.metadataFailures = 100;
        auto again = h.ask("liked", { }, { }, 50);
        check(!again["ok"].boolean() && again["data"].isNull(), "a metadata batch that fails twice answers ok:false");
        auto search = h.ask("search", { }, "never cached");
        check(!search["ok"].boolean(), "search answers ok:false when its batch fails twice");
    }
    {
        Harness h;
        h.http.statusFor["/liked/2"] = 0;
        auto liked = h.ask("liked");
        check(liked["ok"].boolean() && liked["data"]["items"].items().size() == 40, "a list's second piece that fails leaves the first",
            std::to_string(liked["data"]["items"].items().size()));
        check(liked["data"]["next"].integer() == 40, "and its next offset is the first row it doesn't have", std::to_string(liked["data"]["next"].integer()));
        h.http.statusFor.clear();
        auto rest = h.ask("liked", { }, { }, liked["data"]["next"].integer());
        check(rest["ok"].boolean() && rest["data"]["items"].items().size() == 20, "and the next ask fetches that piece again",
            std::to_string(rest["data"]["items"].items().size()));
    }
    {
        Harness h;
        h.ask("liked");
        h.clock.advance(4 * 60 * 1000);
        h.ask("liked", { }, { }, 50);
        h.clock.advance(4 * 60 * 1000);
        int before = h.catalog.requests();
        auto late = h.ask("liked", { }, { }, 50);
        check(late["ok"].boolean() && h.catalog.requests() == before, "a list in use isn't fetched again after five minutes from its first fetch");
    }
    {
        Harness h;
        auto first = h.ask("playlist", playlistUri(9));
        check(first["ok"].boolean() && first["data"]["header"]["count"].integer() == 150, "a big playlist's count is its length");
        auto pieces = [&] {
            int count = 0;
            for (auto& request : h.http.requests)
                count += request.url.find("/playlist/v2/playlist/") != std::string::npos;
            return count;
        };
        check(pieces() == 1 && first["data"]["next"].integer() == 50, "the first page fetches only the piece it shows", std::to_string(pieces()));
        auto last = h.ask("playlist", playlistUri(9), { }, 100);
        check(last["ok"].boolean() && last["data"]["items"].items().size() == 50 && last["data"]["next"].isNull(),
            "a truncated playlist pages on to its last rows", std::to_string(last["data"]["items"].items().size()));
        check(pieces() == 2, "and the next piece comes with the page that needs it", std::to_string(pieces()));
    }
    {
        // A later piece that fails keeps the rows there are, says there is more, and is asked again.
        Harness h;
        h.http.statusFor["/playlist/v2/playlist/" + base62(playlistUri(9)) + "?from="] = 500;
        auto first = h.ask("playlist", playlistUri(9));
        auto second = h.ask("playlist", playlistUri(9), { }, 50);
        check(second["ok"].boolean() && second["data"]["items"].items().size() == 50 && second["data"]["next"].integer() == 100,
            "a playlist page the first piece covers still says more when the next piece fails", std::to_string(second["data"]["items"].items().size()));
        auto third = h.ask("playlist", playlistUri(9), { }, 100);
        check(!third["ok"].boolean(), "the page the failed piece holds is an error, not the end of the playlist");
        auto partial = h.ask("playlist", playlistUri(9), { }, 80);
        check(partial["ok"].boolean() && partial["data"]["items"].items().size() == 20 && partial["data"]["next"].integer() == 100,
            "a short playlist page goes on from its own end", std::to_string(partial["data"]["next"].integer()));
        h.http.statusFor.clear();
        auto again = h.ask("playlist", playlistUri(9), { }, 100);
        check(again["ok"].boolean() && again["data"]["items"].items().size() == 50 && again["data"]["next"].isNull(),
            "asking again fetches that piece", std::to_string(again["data"]["items"].items().size()));
    }
}

void testCatalogPartialFailures()
{
    {
        // A rootlist piece past the first that fails is an error, not an empty library.
        Harness h;
        h.http.rootlistLength = 300;
        h.http.statusFor["/playlist/v2/user/" + kUser + "/rootlist?decorate=revision,attributes,length,owner,capabilities,status_code&from=9"] = 500;
        auto playlists = h.ask("playlists");
        check(!playlists["ok"].boolean() && playlists["data"].isNull(), "a rootlist whose second piece fails answers ok:false");
        h.http.statusFor.clear();
        h.http.rootlistLength = -1;
        auto again = h.ask("playlists");
        check(again["ok"].boolean() && again["data"]["items"].items().size() == 6, "and asking again fetches it all");
    }
    {
        // A later rootlist piece refused with a 4xx is the end, and a transient one is an error.
        Harness h;
        h.http.rootlistLength = 300;
        std::string second = "/playlist/v2/user/" + kUser + "/rootlist?decorate=revision,attributes,length,owner,capabilities,status_code&from=9";
        h.http.statusFor[second] = 429;
        auto limited = h.ask("playlists");
        check(!limited["ok"].boolean(), "a rootlist whose second piece is rate limited answers ok:false");
        h.http.statusFor[second] = 404;
        auto playlists = h.ask("playlists");
        check(playlists["ok"].boolean() && playlists["data"]["items"].items().size() == 6, "a rootlist whose second piece is refused shows what there is",
            std::to_string(playlists["data"]["items"].items().size()));
    }
    {
        // Album and artist rows whose metadata doesn't come are an error, not a shorter page.
        Harness h;
        h.http.metadataPasses = 1;
        auto album = h.ask("album", albumUri(4));
        check(!album["ok"].boolean(), "an album whose track metadata fails answers ok:false");
        h.http.metadataPasses = 1;
        auto artist = h.ask("artist", artistUri(2));
        check(!artist["ok"].boolean(), "an artist whose top tracks' metadata fails answers ok:false");
        h.http.metadataPasses = -1;
        auto albumAgain = h.ask("album", albumUri(4));
        check(albumAgain["ok"].boolean() && albumAgain["data"]["items"].items().size() == 10, "and the album comes whole when asked again");
    }
    {
        // A playlist's first song again at the start of a later piece is a song, not an ignored offset.
        Harness h;
        h.http.repeatFirstSong = true;
        h.ask("playlist", playlistUri(9));
        auto later = h.ask("playlist", playlistUri(9), { }, 100);
        check(later["ok"].boolean() && later["data"]["items"].items().size() == 50 && later["data"]["header"]["count"].integer() == 150,
            "a later piece that opens with the first song keeps its rows", std::to_string(later["data"]["items"].items().size()));
    }
    {
        // A rate limit on a later piece isn't the end of the playlist.
        Harness h;
        h.http.statusFor["/playlist/v2/playlist/" + base62(playlistUri(9)) + "?from="] = 429;
        h.ask("playlist", playlistUri(9));
        auto limited = h.ask("playlist", playlistUri(9), { }, 50);
        check(limited["ok"].boolean() && limited["data"]["next"].integer() == 100, "a rate-limited next piece still says more");
        h.http.statusFor.clear();
        auto rest = h.ask("playlist", playlistUri(9), { }, 100);
        check(rest["ok"].boolean() && rest["data"]["items"].items().size() == 50, "and the next ask fetches it",
            std::to_string(rest["data"]["items"].items().size()));
    }
}

void testItemCacheCap()
{
    Harness h;
    // 30 albums of 10 tracks each go through the cache many times over.
    for (int round = 0; round < 4; ++round)
        for (int a = 0; a < 130; ++a)
            h.ask("album", albumUri(a));
    check(h.catalog.cachedItems() <= kCatalogItemCache, "1,400 rows through the item cache keep it at 1,000", std::to_string(h.catalog.cachedItems()));
}

} // namespace

int main()
{
    testRefusals();
    testParsers();
    testFuzz();
    testCatalog();
    testCatalogFailures();
    testCatalogPartialFailures();
    testItemCacheCap();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
