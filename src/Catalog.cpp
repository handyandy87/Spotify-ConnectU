#include "Catalog.h"

#include "ConnectProto.h"
#include "Json.h"

#include <algorithm>
#include <cstdio>

namespace App {

namespace {

const char* const kContentTypeCollection = "application/vnd.collection-v2.spotify.proto";

std::string escaped(const std::string& text)
{
    std::string out;
    for (unsigned char c : text) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.' || c == '_' || c == '~')
            out += static_cast<char>(c);
        else {
            char hex[4];
            snprintf(hex, sizeof(hex), "%%%02X", c);
            out += hex;
        }
    }
    return out;
}

std::string base62Of(const std::string& uri)
{
    size_t colon = uri.rfind(':');
    return colon == std::string::npos ? std::string() : uri.substr(colon + 1);
}

uint32_t extensionFor(const std::string& kind)
{
    if (kind == "track")
        return kExtensionTrackV4;
    if (kind == "album")
        return kExtensionAlbumV4;
    if (kind == "artist")
        return kExtensionArtistV4;
    if (kind == "show")
        return kExtensionShowV4;
    if (kind == "episode")
        return kExtensionEpisodeV4;
    return 0;
}

void appendItems(std::string& out, const std::vector<CatalogItem>& items)
{
    out += '[';
    for (size_t i = 0; i < items.size(); ++i) {
        if (i)
            out += ',';
        appendCatalogItem(out, items[i]);
    }
    out += ']';
}

// The page's rows and where the next one starts. The next offset counts the source rows the page
// took, so a row with no metadata, which is left out, doesn't shift the next page, and a short page
// goes on from its own end.
void appendPage(std::string& out, const std::vector<CatalogItem>& items, int64_t offset, int64_t total, bool more, const std::string& contextUri,
    size_t consumed = kCatalogPage)
{
    out += "\"items\":";
    appendItems(out, items);
    out += ",\"offset\":" + std::to_string(offset);
    out += ",\"total\":" + std::to_string(total);
    out += ",\"next\":";
    out += more ? std::to_string(offset + static_cast<int64_t>(consumed)) : "null";
    out += ",\"contextUri\":";
    jsonAppendString(out, contextUri);
}

template<typename T>
std::vector<T> slice(const std::vector<T>& all, int64_t offset, size_t count)
{
    if (offset < 0 || static_cast<size_t>(offset) >= all.size())
        return { };
    auto first = all.begin() + offset;
    auto last = all.size() - static_cast<size_t>(offset) > count ? first + static_cast<std::ptrdiff_t>(count) : all.end();
    return std::vector<T>(first, last);
}

size_t sliceSize(size_t size, int64_t offset, size_t count)
{
    if (offset < 0 || static_cast<size_t>(offset) >= size)
        return 0;
    return std::min(count, size - static_cast<size_t>(offset));
}

// A 4xx on a list's later piece says there is no such piece, except for a sign-in refusal, a
// timeout or a rate limit.
bool isEndOfList(int status)
{
    bool transient = status == 401 || status == 403 || status == 408 || status == 429;
    return status >= 400 && status < 500 && !transient;
}

} // namespace

std::string catalogErrorText(int status)
{
    if (status == 0)
        return "Can't reach Spotify right now";
    if (status == 401)
        return "Spotify didn't take the sign-in for that";
    if (status == 404)
        return "That isn't there anymore";
    if (status == 429)
        return "Spotify asked for a pause. Try again in a minute";
    return "Spotify couldn't answer that";
}

Catalog::Catalog(Spclient& spclient, Clock& clock, Hooks hooks)
    : m_spclient(spclient)
    , m_clock(clock)
    , m_hooks(std::move(hooks))
{
}

void Catalog::log(const std::string& line)
{
    if (m_hooks.log)
        m_hooks.log(line);
}

std::string Catalog::userPath() const
{
    return escaped(m_hooks.userName ? m_hooks.userName() : std::string());
}

SpclientResult Catalog::fetch(const char* label, const std::string& method, const std::string& path, const std::string& body,
    const std::string& contentType, const std::vector<std::pair<std::string, std::string>>& headers)
{
    if (m_hooks.cancelled && m_hooks.cancelled())
        return SpclientResult();
    uint64_t started = m_clock.monotonicMs();
    ++m_requests;
    auto result = m_spclient.request(method, path, body, contentType, headers);
    log(std::string("catalog: ") + label + " " + std::to_string(result.status) + ", " + std::to_string(result.body.size()) + " bytes, "
        + std::to_string(m_clock.monotonicMs() - started) + " ms");
    return result;
}

Catalog::Answer Catalog::failure(const SpclientResult& result)
{
    Answer answer;
    answer.status = result.status;
    answer.error = catalogErrorText(result.status);
    answer.unavailable = result.status == 403;
    return answer;
}

std::string Catalog::run(uint32_t id, const Biscotti::Connect::CatalogRequest& request)
{
    uint64_t started = m_clock.monotonicMs();
    int before = m_requests;
    Answer answer;
    const std::string& kind = request.kind;
    if (!m_hooks.userName || m_hooks.userName().empty()) {
        answer.error = "Not signed in";
    } else if (kind == "liked")
        answer = liked(request.offset);
    else if (kind == "albums")
        answer = collectionList("albums", "collection", "album", request.offset);
    else if (kind == "artists")
        answer = collectionList("artists", "artist", "artist", request.offset);
    else if (kind == "shows")
        answer = collectionList("shows", "show", "show", request.offset);
    else if (kind == "playlists")
        answer = playlists(request.offset);
    else if (kind == "playlist")
        answer = playlist(request.uri, request.offset);
    else if (kind == "album")
        answer = album(request.uri);
    else if (kind == "artist")
        answer = artist(request.uri);
    else if (kind == "show")
        answer = show(request.uri, request.offset);
    else if (kind == "search")
        answer = search(request.query, request.offset);
    else if (kind == "browse")
        answer = browse();
    else if (kind == "radio")
        answer = radio(request.uri);
    else
        answer.error = "Not something this app knows";

    log("catalog: " + kind + " answered " + (answer.ok ? "ok" : answer.unavailable ? "unavailable" : "with an error") + " after "
        + std::to_string(m_requests - before) + " requests, " + std::to_string(answer.data.size()) + " bytes to the page, "
        + std::to_string(m_clock.monotonicMs() - started) + " ms");

    std::string out = "{\"id\":" + std::to_string(id) + ",\"kind\":";
    jsonAppendString(out, kind);
    out += answer.ok ? ",\"ok\":true" : ",\"ok\":false";
    out += ",\"status\":" + std::to_string(answer.status);
    out += ",\"error\":";
    if (answer.ok || answer.error.empty())
        out += "null";
    else
        jsonAppendString(out, answer.error);
    out += answer.unavailable ? ",\"unavailable\":true" : ",\"unavailable\":false";
    out += ",\"data\":";
    out += answer.ok ? answer.data : "null";
    out += '}';
    return out;
}

bool Catalog::pageFilled(const UriList& list, int64_t offset, SpclientResult& result)
{
    if (offset <= 0 || list.done || static_cast<size_t>(offset) < list.uris.size())
        return true;
    log("catalog: a list was fetched again and stopped short of the page asked for");
    result.status = 0;
    return false;
}

Catalog::UriList* Catalog::list(const std::string& key, int64_t offset)
{
    auto found = m_lists.find(key);
    uint64_t now = m_clock.monotonicMs();
    if (found != m_lists.end() && (offset == 0 || now - found->second.fetchedAt > kCatalogListMaxAgeMs)) {
        m_lists.erase(found);
        m_listOrder.remove(key);
        found = m_lists.end();
    }
    if (found == m_lists.end()) {
        while (m_lists.size() >= kCatalogListCache && !m_listOrder.empty()) {
            m_lists.erase(m_listOrder.front());
            m_listOrder.pop_front();
        }
        found = m_lists.emplace(key, UriList()).first;
        found->second.fetchedAt = now;
    } else {
        found->second.fetchedAt = now;
        m_listOrder.remove(key);
    }
    m_listOrder.push_back(key);
    return &found->second;
}

bool Catalog::fillContext(UriList& list, const std::string& contextUri, size_t want, SpclientResult& result)
{
    int fetches = 0;
    bool first = list.uris.empty() && !list.done && list.next.empty() && list.pageUrls.empty();
    while (!list.done && list.uris.size() < want && list.uris.size() < kMaxListItems && fetches < kCatalogFetchesPerAnswer) {
        std::string target;
        bool fromPages = false;
        if (first)
            target = contextUri;
        else if (!list.pageUrls.empty()) {
            target = list.pageUrls.front();
            list.pageUrls.erase(list.pageUrls.begin());
            fromPages = true;
        } else if (!list.next.empty())
            target = std::exchange(list.next, std::string());
        else {
            list.done = true;
            break;
        }
        ++fetches;
        std::string path = target.compare(0, 5, "hm://") == 0 ? "/" + target.substr(5) : "/context-resolve/v1/" + target;
        result = fetch("context-resolve", "GET", path, "", "", { { "Accept", "application/json" } });
        // A piece that fails goes back, so the next ask fetches it again.
        auto putBack = [&] {
            if (first)
                return;
            if (fromPages)
                list.pageUrls.insert(list.pageUrls.begin(), target);
            else
                list.next = target;
        };
        if (!result.ok()) {
            putBack();
            return !first;
        }
        JsonValue root;
        ContextPages pages;
        if (!parseJson(result.body, root) || !readContextJson(root, pages)) {
            result.status = 0;
            putBack();
            return !first;
        }
        if (first) {
            list.pageUrls = pages.pageUrls;
            first = false;
        } else {
            for (auto& url : pages.pageUrls)
                if (list.pageUrls.size() < 64)
                    list.pageUrls.push_back(url);
        }
        for (auto& track : pages.tracks) {
            if (list.uris.size() < kMaxListItems)
                list.uris.push_back(track.uri);
        }
        list.next = pages.nextPageUrl;
        if (list.next.empty() && list.pageUrls.empty())
            list.done = true;
    }
    if (list.uris.size() >= kMaxListItems)
        list.done = true;
    if (list.done)
        list.total = static_cast<int64_t>(list.uris.size());
    return true;
}

bool Catalog::fillCollection(UriList& list, const char* set, const char* wantKind, size_t want, SpclientResult& result)
{
    int fetches = 0;
    bool first = list.uris.empty() && list.next.empty() && !list.done;
    while (!list.done && list.uris.size() < want && list.uris.size() < kMaxListItems && fetches < kCatalogFetchesPerAnswer) {
        auto body = encodeCollectionPage(m_hooks.userName(), set, list.next, kCollectionPageLimit);
        ++fetches;
        result = fetch("collection paging", "POST", "/collection/v2/paging", std::string(body.begin(), body.end()), kContentTypeCollection,
            { { "Accept", kContentTypeCollection } });
        if (!result.ok())
            return !first;
        CollectionPage page;
        if (!parseCollectionPage(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), page)) {
            result.status = 0;
            return !first;
        }
        first = false;
        for (auto& uri : page.uris) {
            if (uriKind(uri) == wantKind && list.uris.size() < kMaxListItems)
                list.uris.push_back(uri);
        }
        list.next = page.nextToken;
        if (list.next.empty())
            list.done = true;
    }
    if (list.uris.size() >= kMaxListItems)
        list.done = true;
    if (list.done)
        list.total = static_cast<int64_t>(list.uris.size());
    return true;
}

bool Catalog::loadRootlist(UriList& list, SpclientResult& result)
{
    if (list.done)
        return true;
    std::vector<CatalogItem> raw;
    for (int page = 0; page < 10 && raw.size() < kMaxListItems; ++page) {
        std::string path = "/playlist/v2/user/" + userPath()
            + "/rootlist?decorate=revision,attributes,length,owner,capabilities,status_code&from=" + std::to_string(raw.size())
            + "&length=" + std::to_string(kRootlistPage);
        // A piece that fails fails the whole list: the rows so far aren't kept, so the next ask
        // starts over. A later piece refused with a 4xx is the end, as in playlist().
        result = fetch("rootlist", "GET", path, "", "", { { "Accept", "application/x-protobuf" } });
        if (page > 0 && isEndOfList(result.status)) {
            log("catalog: the rootlist's next piece was refused, showing what there is");
            break;
        }
        if (!result.ok())
            return false;
        PlaylistContent content;
        if (!parsePlaylistContent(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), content)) {
            result.status = 0;
            return false;
        }
        for (auto& item : content.items)
            if (raw.size() < kMaxListItems)
                raw.push_back(item);
        int64_t length = content.length;
        if (content.items.empty() || (length >= 0 && static_cast<int64_t>(raw.size()) >= length) || (length < 0 && !content.truncated))
            break;
    }
    list.rows = flattenRootlist(raw);
    list.total = static_cast<int64_t>(list.rows.size());
    list.done = true;
    return true;
}

const CatalogItem* Catalog::cached(const std::string& uri)
{
    auto found = m_items.find(uri);
    if (found == m_items.end())
        return nullptr;
    m_itemOrder.splice(m_itemOrder.end(), m_itemOrder, found->second);
    return &*found->second;
}

void Catalog::remember(const CatalogItem& item)
{
    if (item.uri.empty())
        return;
    auto found = m_items.find(item.uri);
    if (found != m_items.end()) {
        *found->second = item;
        m_itemOrder.splice(m_itemOrder.end(), m_itemOrder, found->second);
        return;
    }
    while (m_items.size() >= kCatalogItemCache && !m_itemOrder.empty()) {
        m_items.erase(m_itemOrder.front().uri);
        m_itemOrder.pop_front();
    }
    m_itemOrder.push_back(item);
    m_items[item.uri] = std::prev(m_itemOrder.end());
}

bool Catalog::ensureMetadata(const std::vector<std::string>& uris, SpclientResult& failed)
{
    std::vector<std::pair<std::string, uint32_t>> wanted;
    for (auto& uri : uris) {
        uint32_t extension = extensionFor(uriKind(uri));
        if (!extension || m_items.count(uri) || m_missing.count(uri))
            continue;
        bool seen = false;
        for (auto& entity : wanted)
            seen = seen || entity.first == uri;
        if (!seen)
            wanted.emplace_back(uri, extension);
    }
    bool complete = true;
    for (size_t at = 0; at < wanted.size(); at += kMaxMetadataBatch) {
        std::vector<std::pair<std::string, uint32_t>> batch(wanted.begin() + static_cast<std::ptrdiff_t>(at),
            wanted.begin() + static_cast<std::ptrdiff_t>(std::min(wanted.size(), at + kMaxMetadataBatch)));
        auto body = encodeMetadataRequest(batch);
        SpclientResult result;
        for (int attempt = 0; attempt < 2; ++attempt) {
            result = fetch("extended-metadata", "POST", "/extended-metadata/v0/extended-metadata", std::string(body.begin(), body.end()),
                "application/x-protobuf", { { "Accept", "application/x-protobuf" } });
            if (result.ok())
                break;
            log("catalog: an extended-metadata batch failed, " + std::string(attempt ? "giving up" : "trying it once more"));
        }
        if (!result.ok()) {
            complete = false;
            failed = result;
            continue;
        }
        auto data = reinterpret_cast<const uint8_t*>(result.body.data());
        std::vector<std::pair<std::string, std::string>> entities;
        bool parsed = true;
        for (uint32_t kind : { kExtensionTrackV4, kExtensionAlbumV4, kExtensionArtistV4, kExtensionShowV4, kExtensionEpisodeV4 }) {
            bool asked = false;
            for (auto& entry : batch)
                asked = asked || entry.second == kind;
            if (!asked)
                continue;
            if (!parseMetadataEntities(data, result.body.size(), kind, entities)) {
                log("catalog: an extended-metadata answer that doesn't parse");
                parsed = false;
                break;
            }
            for (auto& entity : entities) {
                auto bytes = reinterpret_cast<const uint8_t*>(entity.second.data());
                CatalogItem item;
                bool ok = false;
                if (kind == kExtensionTrackV4)
                    ok = parseTrackItem(bytes, entity.second.size(), item);
                else if (kind == kExtensionAlbumV4) {
                    AlbumInfo album;
                    ok = parseAlbumInfo(bytes, entity.second.size(), album);
                    item = album.album;
                } else if (kind == kExtensionArtistV4) {
                    ArtistInfo artist;
                    ok = parseArtistInfo(bytes, entity.second.size(), std::string(), artist);
                    item = artist.artist;
                } else if (kind == kExtensionShowV4) {
                    ShowInfo show;
                    ok = parseShowInfo(bytes, entity.second.size(), show);
                    item = show.show;
                } else
                    ok = parseEpisodeItem(bytes, entity.second.size(), item);
                if (!ok)
                    continue;
                if (!entity.first.empty() && uriKind(entity.first) == uriKind(item.uri))
                    item.uri = entity.first;
                remember(item);
            }
        }
        if (!parsed) {
            complete = false;
            failed.status = 0;
            continue;
        }
        for (auto& entry : batch) {
            if (m_items.count(entry.first))
                continue;
            if (m_missing.size() >= kCatalogItemCache)
                m_missing.clear();
            m_missing.insert(entry.first);
        }
    }
    return complete;
}

std::vector<CatalogItem> Catalog::rows(const std::vector<std::string>& uris)
{
    m_rowsComplete = ensureMetadata(uris, m_rowsFailure);
    std::vector<CatalogItem> out;
    for (auto& uri : uris) {
        if (auto* item = cached(uri))
            out.push_back(*item);
    }
    return out;
}

void Catalog::markLiked(std::vector<CatalogItem>& items)
{
    std::vector<CatalogItem*> pointers;
    for (auto& item : items)
        pointers.push_back(&item);
    markLiked(pointers);
}

void Catalog::markLiked(std::vector<CatalogItem*>& items)
{
    // Tracks and albums are in the "collection" set, followed artists in "artist", shows in "show".
    for (const char* set : { "collection", "artist", "show" }) {
        std::vector<CatalogItem*> asked;
        std::vector<std::string> uris;
        for (auto* item : items) {
            const std::string& type = item->type;
            bool inSet = std::string(set) == "collection" ? (type == "track" || type == "album") : type == set;
            if (inSet && !item->uri.empty() && uris.size() < 200) {
                asked.push_back(item);
                uris.push_back(item->uri);
            }
        }
        if (uris.empty())
            continue;
        auto body = encodeCollectionContains(m_hooks.userName(), set, uris);
        auto result = fetch("collection contains", "POST", "/collection/v2/contains", std::string(body.begin(), body.end()),
            kContentTypeCollection, { { "Accept", kContentTypeCollection } });
        std::vector<bool> found;
        if (!result.ok() || !parseCollectionContains(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), found))
            continue;
        for (size_t i = 0; i < asked.size() && i < found.size(); ++i)
            asked[i]->liked = found[i];
    }
}

Catalog::Answer Catalog::liked(int64_t offset)
{
    std::string contextUri = "spotify:user:" + (m_hooks.userName ? m_hooks.userName() : std::string()) + ":collection";
    UriList* source = list("liked", offset);
    SpclientResult result;
    if (!fillContext(*source, contextUri, static_cast<size_t>(offset) + kCatalogPage, result))
        return failure(result);
    if (!pageFilled(*source, offset, result))
        return failure(result);
    auto page = rows(slice(source->uris, offset, kCatalogPage));
    if (!m_rowsComplete)
        return failure(m_rowsFailure);
    for (auto& item : page)
        item.liked = true;
    bool more = static_cast<size_t>(offset) + kCatalogPage < source->uris.size() || !source->done;
    Answer answer;
    answer.ok = true;
    answer.status = 200;
    answer.data = "{";
    appendPage(answer.data, page, offset, source->total, more, contextUri, sliceSize(source->uris.size(), offset, kCatalogPage));
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::collectionList(const char* kind, const char* set, const char* wantKind, int64_t offset)
{
    UriList* source = list(kind, offset);
    SpclientResult result;
    if (!fillCollection(*source, set, wantKind, static_cast<size_t>(offset) + kCatalogPage, result))
        return failure(result);
    if (!pageFilled(*source, offset, result))
        return failure(result);
    auto page = rows(slice(source->uris, offset, kCatalogPage));
    if (!m_rowsComplete)
        return failure(m_rowsFailure);
    for (auto& item : page)
        item.liked = true;
    bool more = static_cast<size_t>(offset) + kCatalogPage < source->uris.size() || !source->done;
    Answer answer;
    answer.ok = true;
    answer.status = 200;
    answer.data = "{";
    appendPage(answer.data, page, offset, source->total, more, "", sliceSize(source->uris.size(), offset, kCatalogPage));
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::playlists(int64_t offset)
{
    UriList* source = list("playlists", offset);
    SpclientResult result;
    if (!loadRootlist(*source, result))
        return failure(result);
    auto page = slice(source->rows, offset, kRootlistPage);
    bool more = static_cast<size_t>(offset) + kRootlistPage < source->rows.size();
    Answer answer;
    answer.ok = true;
    answer.status = 200;
    answer.data = "{";
    appendPage(answer.data, page, offset, source->total, more, "", kRootlistPage);
    answer.data += '}';
    return answer;
}

namespace {

// A later piece that says it starts somewhere other than where it was asked to, or carries no
// position, and repeats the playlist's opening rows in full, is the start again. A song that is
// both first and first in a later piece isn't enough.
bool ignoredOffset(const PlaylistContent& piece, const std::vector<std::string>& uris)
{
    if (piece.items.empty() || uris.empty() || piece.position == static_cast<int64_t>(uris.size()))
        return false;
    size_t compare = std::min(piece.items.size(), uris.size());
    for (size_t i = 0; i < compare; ++i)
        if (piece.items[i].uri != uris[i])
            return false;
    return true;
}

} // namespace

Catalog::Answer Catalog::playlist(const std::string& uri, int64_t offset)
{
    if (uriKind(uri) != "playlist") {
        Answer answer;
        answer.error = "That isn't a playlist";
        return answer;
    }
    UriList* source = list("playlist " + uri, offset);
    // Pieces up to one row past the page asked for, so the answer knows whether there is more; the
    // rest come with later pages.
    size_t want = static_cast<size_t>(offset) + kCatalogPage + 1;
    std::string base = "/playlist/v2/playlist/" + base62Of(uri);
    int fetches = 0;
    while (!source->done && (source->pieces == 0 || source->uris.size() < want) && fetches < kCatalogFetchesPerAnswer) {
        PlaylistContent& content = source->header;
        PlaylistContent more;
        ++fetches;
        if (source->pieces == 0) {
            auto result = fetch("playlist", "GET", base, "", "", { { "Accept", "application/x-protobuf" } });
            if (!result.ok())
                return failure(result);
            if (!parsePlaylistContent(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), source->header)) {
                result.status = 0;
                return failure(result);
            }
        } else {
            auto next = fetch("playlist", "GET", base + "?from=" + std::to_string(source->uris.size()) + "&length=" + std::to_string(kRootlistPage), "", "",
                { { "Accept", "application/x-protobuf" } });
            if (!next.ok() || !parsePlaylistContent(reinterpret_cast<const uint8_t*>(next.body.data()), next.body.size(), more)) {
                // A 4xx that isEndOfList is the end. Anything else isn't: the rows there are stay,
                // and the next ask fetches the piece again.
                if (isEndOfList(next.status)) {
                    log("catalog: a playlist's next piece was refused, showing what there is");
                    source->done = true;
                    break;
                }
                if (static_cast<size_t>(offset) >= source->uris.size()) {
                    log("catalog: a playlist's next piece didn't come, the page asked for is an error");
                    if (next.ok())
                        next.status = 0;
                    return failure(next);
                }
                log("catalog: a playlist's next piece didn't come, showing what there is with more to come");
                break;
            }
        }
        PlaylistContent& piece = source->pieces > 0 ? more : content;
        size_t before = source->uris.size();
        if (source->pieces > 0 && ignoredOffset(piece, source->uris)) {
            log("catalog: a playlist ignored the offset, showing what there is");
            source->done = true;
            break;
        }
        for (auto& item : piece.items) {
            std::string kind = uriKind(item.uri);
            if ((kind == "track" || kind == "episode") && source->uris.size() < kMaxListItems)
                source->uris.push_back(item.uri);
        }
        piece.items.clear();
        ++source->pieces;
        source->done = source->uris.size() == before || source->uris.size() >= kMaxListItems
            || (content.length >= 0 && static_cast<int64_t>(source->uris.size()) >= content.length) || (content.length < 0 && !piece.truncated)
            || source->pieces >= 10;
    }
    if (source->done)
        source->total = static_cast<int64_t>(source->uris.size());
    auto page = rows(slice(source->uris, offset, kCatalogPage));
    if (!m_rowsComplete)
        return failure(m_rowsFailure);
    markLiked(page);
    const PlaylistContent& header = source->header;
    Answer answer;
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"header\":{\"uri\":";
    jsonAppendString(answer.data, uri);
    answer.data += ",\"title\":";
    jsonAppendString(answer.data, header.title);
    answer.data += ",\"owner\":";
    jsonAppendString(answer.data, header.owner);
    answer.data += ",\"description\":";
    jsonAppendString(answer.data, header.description);
    answer.data += ",\"art\":";
    jsonAppendString(answer.data, header.covers.art);
    answer.data += ",\"count\":" + std::to_string(header.length >= 0 ? header.length : source->total) + "},";
    bool more = static_cast<size_t>(offset) + kCatalogPage < source->uris.size() || !source->done;
    appendPage(answer.data, page, offset, source->total, more, uri, sliceSize(source->uris.size(), offset, kCatalogPage));
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::album(const std::string& uri)
{
    Answer answer;
    if (uriKind(uri) != "album") {
        answer.error = "That isn't an album";
        return answer;
    }
    auto body = encodeMetadataRequest({ { uri, kExtensionAlbumV4 } });
    auto result = fetch("album", "POST", "/extended-metadata/v0/extended-metadata", std::string(body.begin(), body.end()), "application/x-protobuf",
        { { "Accept", "application/x-protobuf" } });
    if (!result.ok())
        return failure(result);
    std::vector<std::pair<std::string, std::string>> entities;
    AlbumInfo info;
    if (!parseMetadataEntities(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), kExtensionAlbumV4, entities) || entities.empty()
        || !parseAlbumInfo(reinterpret_cast<const uint8_t*>(entities[0].second.data()), entities[0].second.size(), info)) {
        answer.status = result.status;
        answer.error = catalogErrorText(404);
        return answer;
    }
    info.album.uri = uri;
    remember(info.album);
    std::vector<std::string> missing;
    for (auto& track : info.tracks)
        if (track.title.empty())
            missing.push_back(track.uri);
    SpclientResult failed;
    if (!ensureMetadata(missing, failed))
        return failure(failed);
    for (auto& track : info.tracks) {
        if (!track.title.empty())
            continue;
        if (auto* item = cached(track.uri)) {
            CatalogItem full = *item;
            if (full.covers.art.empty())
                full.covers = info.album.covers;
            track = full;
        }
    }
    std::vector<CatalogItem> tracks;
    for (auto& track : info.tracks)
        if (!track.title.empty())
            tracks.push_back(track);
    std::vector<CatalogItem*> marks { &info.album };
    for (auto& track : tracks)
        marks.push_back(&track);
    markLiked(marks);
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"header\":{\"uri\":";
    jsonAppendString(answer.data, uri);
    answer.data += ",\"title\":";
    jsonAppendString(answer.data, info.album.title);
    answer.data += ",\"artist\":";
    jsonAppendString(answer.data, info.album.subtitle);
    answer.data += ",\"artistUri\":";
    jsonAppendString(answer.data, info.album.artistUri);
    answer.data += ",\"year\":" + std::to_string(info.album.year) + ",\"albumType\":";
    jsonAppendString(answer.data, info.album.albumType);
    answer.data += ",\"art\":";
    jsonAppendString(answer.data, info.album.covers.art);
    answer.data += info.album.liked ? ",\"liked\":true" : ",\"liked\":false";
    answer.data += ",\"count\":" + std::to_string(tracks.size()) + "},";
    appendPage(answer.data, tracks, 0, static_cast<int64_t>(tracks.size()), false, uri);
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::artist(const std::string& uri)
{
    Answer answer;
    if (uriKind(uri) != "artist") {
        answer.error = "That isn't an artist";
        return answer;
    }
    auto body = encodeMetadataRequest({ { uri, kExtensionArtistV4 } });
    auto result = fetch("artist", "POST", "/extended-metadata/v0/extended-metadata", std::string(body.begin(), body.end()), "application/x-protobuf",
        { { "Accept", "application/x-protobuf" } });
    if (!result.ok())
        return failure(result);
    std::vector<std::pair<std::string, std::string>> entities;
    ArtistInfo info;
    std::string country = m_hooks.country ? m_hooks.country() : std::string();
    if (!parseMetadataEntities(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), kExtensionArtistV4, entities) || entities.empty()
        || !parseArtistInfo(reinterpret_cast<const uint8_t*>(entities[0].second.data()), entities[0].second.size(), country, info)) {
        answer.status = result.status;
        answer.error = catalogErrorText(404);
        return answer;
    }
    info.artist.uri = uri;
    remember(info.artist);
    // Top tracks, albums and singles come as gids; their names and covers are fetched, ten top
    // tracks and twenty of each group at most.
    if (info.topTracks.size() > 10)
        info.topTracks.resize(10);
    if (info.albums.size() > 20)
        info.albums.resize(20);
    if (info.singles.size() > 20)
        info.singles.resize(20);
    std::vector<std::string> wanted;
    for (auto* group : { &info.topTracks, &info.albums, &info.singles })
        for (auto& item : *group)
            if (item.title.empty() || item.covers.art.empty())
                wanted.push_back(item.uri);
    SpclientResult failed;
    if (!ensureMetadata(wanted, failed))
        return failure(failed);
    auto fill = [this](std::vector<CatalogItem>& group) {
        std::vector<CatalogItem> out;
        for (auto& item : group) {
            if (item.title.empty() || item.covers.art.empty()) {
                if (auto* full = cached(item.uri))
                    out.push_back(*full);
                else if (!item.title.empty())
                    out.push_back(item);
            } else
                out.push_back(item);
        }
        group = out;
    };
    fill(info.topTracks);
    fill(info.albums);
    fill(info.singles);
    std::vector<CatalogItem*> marks { &info.artist };
    for (auto& track : info.topTracks)
        marks.push_back(&track);
    markLiked(marks);
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"header\":{\"uri\":";
    jsonAppendString(answer.data, uri);
    answer.data += ",\"title\":";
    jsonAppendString(answer.data, info.artist.title);
    answer.data += ",\"art\":";
    jsonAppendString(answer.data, info.artist.covers.art);
    answer.data += info.artist.liked ? ",\"liked\":true}" : ",\"liked\":false}";
    answer.data += ",\"topTracks\":";
    appendItems(answer.data, info.topTracks);
    answer.data += ",\"albums\":";
    appendItems(answer.data, info.albums);
    answer.data += ",\"singles\":";
    appendItems(answer.data, info.singles);
    answer.data += ",\"related\":";
    appendItems(answer.data, info.related);
    answer.data += ",\"contextUri\":";
    jsonAppendString(answer.data, uri);
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::show(const std::string& uri, int64_t offset)
{
    Answer answer;
    if (uriKind(uri) != "show") {
        answer.error = "That isn't a podcast";
        return answer;
    }
    UriList* source = list("show " + uri, offset);
    if (!source->done) {
        auto body = encodeMetadataRequest({ { uri, kExtensionShowV4 } });
        auto result = fetch("show", "POST", "/extended-metadata/v0/extended-metadata", std::string(body.begin(), body.end()), "application/x-protobuf",
            { { "Accept", "application/x-protobuf" } });
        if (!result.ok())
            return failure(result);
        std::vector<std::pair<std::string, std::string>> entities;
        ShowInfo info;
        if (!parseMetadataEntities(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), kExtensionShowV4, entities)
            || entities.empty() || !parseShowInfo(reinterpret_cast<const uint8_t*>(entities[0].second.data()), entities[0].second.size(), info)) {
            answer.status = result.status;
            answer.error = catalogErrorText(404);
            return answer;
        }
        info.show.uri = uri;
        source->rows = { info.show };
        for (auto& episode : info.episodes)
            source->uris.push_back(episode.uri);
        source->total = static_cast<int64_t>(source->uris.size());
        source->done = true;
    }
    CatalogItem header = source->rows.empty() ? CatalogItem() : source->rows[0];
    std::vector<CatalogItem*> marks { &header };
    markLiked(marks);
    auto page = rows(slice(source->uris, offset, kCatalogPage));
    if (!m_rowsComplete)
        return failure(m_rowsFailure);
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"header\":{\"uri\":";
    jsonAppendString(answer.data, uri);
    answer.data += ",\"title\":";
    jsonAppendString(answer.data, header.title);
    answer.data += ",\"publisher\":";
    jsonAppendString(answer.data, header.subtitle);
    answer.data += ",\"description\":";
    jsonAppendString(answer.data, header.description);
    answer.data += ",\"art\":";
    jsonAppendString(answer.data, header.covers.art);
    answer.data += header.liked ? ",\"liked\":true}," : ",\"liked\":false},";
    bool more = static_cast<size_t>(offset) + kCatalogPage < source->uris.size();
    appendPage(answer.data, page, offset, source->total, more, "");
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::search(const std::string& query, int64_t offset)
{
    std::string contextUri = searchContextUri(query);
    UriList* source = list("search " + query, offset);
    SpclientResult result;
    if (!fillContext(*source, contextUri, static_cast<size_t>(offset) + kCatalogPage, result))
        return failure(result);
    if (!pageFilled(*source, offset, result))
        return failure(result);
    auto tracks = rows(slice(source->uris, offset, kCatalogPage));
    if (!m_rowsComplete)
        return failure(m_rowsFailure);
    markLiked(tracks);
    // The first page also lists the albums and artists of its tracks, ten of each, in the order
    // they first come.
    std::vector<CatalogItem> albums;
    std::vector<CatalogItem> artists;
    if (offset == 0) {
        std::vector<std::string> artistUris;
        for (auto& track : tracks) {
            bool seenAlbum = track.albumUri.empty();
            for (auto& album : albums)
                seenAlbum = seenAlbum || album.uri == track.albumUri;
            if (!seenAlbum && albums.size() < 10) {
                CatalogItem album;
                album.type = "album";
                album.uri = track.albumUri;
                album.title = track.album;
                album.subtitle = track.subtitle;
                album.covers = track.covers;
                albums.push_back(album);
            }
            if (!track.artistUri.empty() && artistUris.size() < 10
                && std::find(artistUris.begin(), artistUris.end(), track.artistUri) == artistUris.end())
                artistUris.push_back(track.artistUri);
        }
        artists = rows(artistUris);
        std::vector<CatalogItem*> marks;
        for (auto& album : albums)
            marks.push_back(&album);
        for (auto& artist : artists)
            marks.push_back(&artist);
        markLiked(marks);
    }
    bool more = static_cast<size_t>(offset) + kCatalogPage < source->uris.size() || !source->done;
    Answer answer;
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"query\":";
    jsonAppendString(answer.data, query);
    answer.data += ",\"tracks\":";
    appendItems(answer.data, tracks);
    answer.data += ",\"albums\":";
    appendItems(answer.data, albums);
    answer.data += ",\"artists\":";
    appendItems(answer.data, artists);
    if (m_hooks.webApi)
        answer.data += ",\"playlists\":[],\"shows\":[],\"webApi\":true,\"unavailable\":[\"playlists\",\"shows\"]";
    answer.data += ",\"offset\":" + std::to_string(offset) + ",\"total\":" + std::to_string(source->total) + ",\"next\":";
    answer.data += more ? std::to_string(offset + static_cast<int64_t>(kCatalogPage)) : "null";
    answer.data += ",\"contextUri\":";
    jsonAppendString(answer.data, contextUri);
    answer.data += '}';
    return answer;
}

Catalog::Answer Catalog::browse()
{
    // Built from what the session can reach: the user's own playlists, albums and artists, and a
    // radio from what's playing. A shelf whose request fails is left out.
    struct Shelf {
        const char* id;
        const char* title;
        std::vector<CatalogItem> items;
    };
    std::vector<Shelf> shelves;
    SpclientResult result;
    int failed = 0;
    int lastStatus = 0;

    CatalogItem playing = m_hooks.nowPlaying ? m_hooks.nowPlaying() : CatalogItem();
    if (uriKind(playing.uri) == "track") {
        CatalogItem radio;
        radio.type = "playlist";
        radio.uri = playing.uri;
        radio.title = "Radio from " + playing.title;
        radio.subtitle = "Spotify";
        radio.covers = playing.covers;
        shelves.push_back({ "radio", "Radio", { radio } });
    }

    UriList* lists = list("playlists", 0);
    if (loadRootlist(*lists, result)) {
        std::vector<CatalogItem> items;
        for (auto& item : lists->rows)
            if (item.type == "playlist" && items.size() < kBrowseShelf)
                items.push_back(item);
        if (!items.empty())
            shelves.push_back({ "playlists", "Your playlists", items });
    } else {
        ++failed;
        lastStatus = result.status;
    }

    for (auto shelf : { std::make_pair("albums", "album"), std::make_pair("artists", "artist") }) {
        UriList* source = list(shelf.first, 0);
        const char* set = std::string(shelf.first) == "albums" ? "collection" : "artist";
        if (!fillCollection(*source, set, shelf.second, kBrowseShelf, result)) {
            ++failed;
            lastStatus = result.status;
            continue;
        }
        auto items = rows(slice(source->uris, 0, kBrowseShelf));
        for (auto& item : items)
            item.liked = true;
        if (!items.empty())
            shelves.push_back({ shelf.first, std::string(shelf.first) == "albums" ? "Your albums" : "Your artists", items });
    }

    if (shelves.empty() && failed) {
        result.status = lastStatus;
        return failure(result);
    }
    Answer answer;
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"shelves\":[";
    for (size_t i = 0; i < shelves.size(); ++i) {
        if (i)
            answer.data += ',';
        answer.data += "{\"id\":";
        jsonAppendString(answer.data, shelves[i].id);
        answer.data += ",\"title\":";
        jsonAppendString(answer.data, shelves[i].title);
        answer.data += ",\"items\":";
        appendItems(answer.data, shelves[i].items);
        answer.data += '}';
    }
    answer.data += m_hooks.webApi ? "],\"webApi\":true,\"unavailable\":[\"newReleases\",\"genres\",\"home\"]}" : "]}";
    return answer;
}

Catalog::Answer Catalog::radio(const std::string& uri)
{
    Answer answer;
    if (uriKind(uri) != "track") {
        answer.error = "Radio starts from a track";
        return answer;
    }
    auto result = fetch("radio", "GET", "/inspiredby-mix/v2/seed_to_playlist/" + uri + "?response-format=json", "", "",
        { { "Accept", "application/json" } });
    if (!result.ok())
        return failure(result);
    JsonValue root;
    std::string playlist;
    if (parseJson(result.body, root))
        playlist = radioPlaylistUri(root);
    if (playlist.empty()) {
        answer.status = result.status;
        answer.error = "Spotify has no radio for that";
        return answer;
    }
    answer.ok = true;
    answer.status = 200;
    answer.data = "{\"uri\":";
    jsonAppendString(answer.data, playlist);
    answer.data += '}';
    return answer;
}

} // namespace App
