// The page's library, browse and search, answered from spclient with the session's own token: Liked
// Songs and search through context-resolve, the rootlist and playlists through the playlist service,
// saved albums, followed artists and saved shows through the collection's pages, albums, artists,
// shows and every row's names and covers through extended-metadata, hearts through the collection's
// contains, and radio through inspiredby-mix. Nothing here needs a registered app.
//
// run() blocks for the requests one answer takes and gives back the catalog event's JSON. A Catalog
// is used by one thread at a time: the network thread, or the catalog row when the driver has one,
// and that row runs one request at a time, so the caches take no lock. Lists are cached a few at a time so the next page doesn't fetch the list again, and
// the rows' metadata is cached in an LRU. Each request logs its kind, status, bytes and ms, never a
// uri, a name or the account.
#pragma once

#include "CatalogProto.h"
#include "Clock.h"
#include "ConnectModel.h"
#include "Spclient.h"

#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace App {

// Rows a list answer carries, and the rootlist's.
constexpr size_t kCatalogPage = 50;
constexpr size_t kRootlistPage = 100;
// Rows kept with their metadata, and lists kept for paging.
constexpr size_t kCatalogItemCache = 1000;
constexpr size_t kCatalogListCache = 6;
// A cached list is fetched again after this long, and always for offset 0.
constexpr uint64_t kCatalogListMaxAgeMs = 5 * 60 * 1000;
// How many requests one answer may make to fill its page from a list's source.
constexpr int kCatalogFetchesPerAnswer = 6;
// The collection's page size asked for.
constexpr int kCollectionPageLimit = 300;
// Rows each browse shelf shows.
constexpr size_t kBrowseShelf = 12;

class Catalog {
public:
    struct Hooks {
        std::function<std::string()> userName;
        // The account's country from the access point, empty before it says.
        std::function<std::string()> country;
        // The track playing on this device, for the radio shelf; an item with no uri when none.
        std::function<CatalogItem()> nowPlaying;
        std::function<void(const std::string&)> log;
        // Whether the parts that need the public Web API are on: the answers then mark new releases,
        // genres, the home feed, and playlists and podcasts in search as unavailable. Off, they say
        // nothing about them. CONNECT_WEBAPI=1.
        bool webApi { false };
        // True once the work is being abandoned: a call then answers with no reply without
        // asking the service.
        std::function<bool()> cancelled;
    };

    Catalog(Spclient&, Clock&, Hooks);

    // The catalog event's detail: {id, kind, ok, status, error, unavailable, data}.
    std::string run(uint32_t id, const Biscotti::Connect::CatalogRequest&);

    // For the tests.
    size_t cachedItems() const { return m_items.size(); }
    size_t cachedLists() const { return m_lists.size(); }
    int requests() const { return m_requests; }

private:
    struct Answer {
        bool ok { false };
        int status { 0 };
        std::string error;
        bool unavailable { false };
        std::string data;
    };

    // A list of uris read from its source a piece at a time.
    struct UriList {
        std::vector<std::string> uris;
        // context-resolve's next page, or the collection's token; empty with done at the end.
        std::string next;
        std::vector<std::string> pageUrls;
        bool done { false };
        int64_t total { -1 };
        uint64_t fetchedAt { 0 };
        PlaylistContent header;
        std::vector<CatalogItem> rows;
        // A playlist's pieces fetched so far, the first with the header.
        int pieces { 0 };
    };

    SpclientResult fetch(const char* label, const std::string& method, const std::string& path, const std::string& body = { },
        const std::string& contentType = { }, const std::vector<std::pair<std::string, std::string>>& headers = { });
    Answer failure(const SpclientResult&);

    Answer liked(int64_t offset);
    Answer collectionList(const char* kind, const char* set, const char* uriKind, int64_t offset);
    Answer playlists(int64_t offset);
    Answer playlist(const std::string& uri, int64_t offset);
    Answer album(const std::string& uri);
    Answer artist(const std::string& uri);
    Answer show(const std::string& uri, int64_t offset);
    Answer search(const std::string& query, int64_t offset);
    Answer browse();
    Answer radio(const std::string& uri);

    UriList* list(const std::string& key, int64_t offset);
    // Reads context-resolve pages into the list until it holds want uris or ends. False when the
    // first request fails, with result set.
    bool fillContext(UriList&, const std::string& contextUri, size_t want, SpclientResult& result);
    bool fillCollection(UriList&, const char* set, const char* uriKind, size_t want, SpclientResult& result);
    bool loadRootlist(UriList&, SpclientResult& result);

    // The rows for the uris, metadata fetched for what isn't cached. Uris nothing came back for are
    // left out.
    std::vector<CatalogItem> rows(const std::vector<std::string>& uris);
    // False when a batch failed twice or didn't parse, with failed set to its result.
    bool ensureMetadata(const std::vector<std::string>& uris, SpclientResult& failed);
    // False when a list that was fetched again stops short of the offset asked for.
    bool pageFilled(const UriList&, int64_t offset, SpclientResult& result);
    // Fills liked from the collection's contains, per set.
    void markLiked(std::vector<CatalogItem>&);
    void markLiked(std::vector<CatalogItem*>&);

    const CatalogItem* cached(const std::string& uri);
    void remember(const CatalogItem&);

    std::string userPath() const;
    void log(const std::string&);

    Spclient& m_spclient;
    Clock& m_clock;
    Hooks m_hooks;
    int m_requests { 0 };
    bool m_rowsComplete { true };
    SpclientResult m_rowsFailure;
    // Rows a metadata answer had nothing for, not asked again.
    std::unordered_set<std::string> m_missing;

    std::list<CatalogItem> m_itemOrder;
    std::unordered_map<std::string, std::list<CatalogItem>::iterator> m_items;
    std::map<std::string, UriList> m_lists;
    std::list<std::string> m_listOrder;
};

// What the page shows for a request that failed with this status.
std::string catalogErrorText(int status);

} // namespace App
