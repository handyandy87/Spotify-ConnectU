#include "Spclient.h"

#include "ConnectProto.h"
#include "Json.h"

#include <algorithm>
#include <strings.h>

namespace App {

namespace {

constexpr size_t kMaxResolveEntries = 32;

void readList(const JsonValue& list, std::vector<ApAddress>& out)
{
    std::vector<std::string> entries;
    for (auto& item : list.items()) {
        if (item.isString() && entries.size() < kMaxResolveEntries)
            entries.push_back(item.string());
    }
    out = orderAccessPoints(entries);
}

// "/context-resolve/v1/..." and the like: the first segment, for the log.
std::string pathKind(const std::string& path)
{
    size_t end = path.find('/', 1);
    return path.substr(0, end == std::string::npos ? std::min<size_t>(path.size(), 32) : std::min<size_t>(end, 32));
}

} // namespace

bool parseServiceResolve(const std::string& json, std::vector<ApAddress>& dealers, std::vector<ApAddress>& spclients)
{
    dealers.clear();
    spclients.clear();
    JsonValue root;
    JsonLimits limits;
    limits.maxBytes = kMaxApResolveBody;
    limits.maxDepth = 16;
    if (!parseJson(json, root, limits) || !root.isObject())
        return false;
    readList(root["dealer"], dealers);
    readList(root["spclient"], spclients);
    return true;
}

ServiceResolver::ServiceResolver(HttpClient& http)
    : m_http(http)
{
}

void ServiceResolver::fetch()
{
    m_fetched = true;
    m_fromService = false;
    m_dealerAt = 0;
    m_spclientAt = 0;
    HttpClientRequest request;
    request.url = kServiceResolveUrl;
    request.timeoutMs = kApResolveTimeoutMs;
    HttpClientResponse response;
    std::vector<ApAddress> dealers;
    std::vector<ApAddress> spclients;
    if (m_http.perform(request, response) && response.status == 200 && response.body.size() <= kMaxApResolveBody
        && parseServiceResolve(response.body, dealers, spclients)) {
        m_fromService = !dealers.empty() || !spclients.empty();
    } else if (m_log)
        m_log("apresolve: no usable answer for the dealer and spclient, status " + std::to_string(response.status));
    m_dealers = dealers.empty() ? std::vector<ApAddress> { kFallbackDealer } : dealers;
    m_spclients = spclients.empty() ? std::vector<ApAddress> { kFallbackSpclient } : spclients;
    if (m_log)
        m_log("apresolve: " + std::to_string(m_dealers.size()) + " dealers, " + std::to_string(m_spclients.size()) + " spclients");
}

ApAddress ServiceResolver::dealer()
{
    if (!m_fetched)
        fetch();
    return m_dealers[m_dealerAt % m_dealers.size()];
}

ApAddress ServiceResolver::spclient()
{
    if (!m_fetched)
        fetch();
    return m_spclients[m_spclientAt % m_spclients.size()];
}

void ServiceResolver::dealerFailed()
{
    if (++m_dealerAt >= m_dealers.size())
        m_fetched = false;
}

void ServiceResolver::spclientFailed()
{
    if (++m_spclientAt >= m_spclients.size())
        m_fetched = false;
}

std::string SpclientResult::header(const char* name) const
{
    for (auto& entry : headers) {
        if (strcasecmp(entry.first.c_str(), name) == 0)
            return entry.second;
    }
    return { };
}

Spclient::Spclient(HttpClient& http, ServiceResolver& resolver, TokenSource token)
    : m_http(http)
    , m_resolver(resolver)
    , m_token(std::move(token))
{
}

void Spclient::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

SpclientResult Spclient::request(const std::string& method, const std::string& path, const std::string& body, const std::string& contentType,
    const std::vector<std::pair<std::string, std::string>>& headers)
{
    SpclientResult result;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::string token;
        auto tokenResult = m_token ? m_token(token, attempt > 0) : TokenProvider::Result::Unavailable;
        if (tokenResult != TokenProvider::Result::Ok) {
            result = SpclientResult();
            result.tokenRefused = tokenResult == TokenProvider::Result::Refused;
            result.tokenUnavailable = !result.tokenRefused;
            return result;
        }
        ApAddress host = m_resolver.spclient();
        HttpClientRequest request;
        request.method = method;
        request.url = "https://" + host.host + ":" + std::to_string(host.port) + path;
        request.timeoutMs = kSpclientTimeoutMs;
        request.headers.emplace_back("Authorization", "Bearer " + token);
        token.assign(token.size(), '\0');
        if (!contentType.empty())
            request.headers.emplace_back("Content-Type", contentType);
        for (auto& header : headers)
            request.headers.push_back(header);
        request.body = body;
        HttpClientResponse response;
        ++m_requests;
        bool answered = m_http.perform(request, response);
        request.headers[0].second.assign(request.headers[0].second.size(), '\0');
        result = SpclientResult();
        if (!answered) {
            log("spclient: " + method + " " + pathKind(path) + " got no answer: " + response.error);
            m_resolver.spclientFailed();
            return result;
        }
        result.status = response.status;
        result.body = std::move(response.body);
        result.headers = std::move(response.headers);
        log("spclient: " + method + " " + pathKind(path) + " " + std::to_string(result.status) + ", " + std::to_string(result.body.size()) + " bytes");
        if (result.status != 401)
            return result;
    }
    result.tokenRefused = true;
    return result;
}

SpclientResult Spclient::putState(const std::string& deviceId, const std::string& connectionId, const std::vector<uint8_t>& body)
{
    return request("PUT", "/connect-state/v1/devices/" + deviceId, std::string(body.begin(), body.end()), "application/x-protobuf",
        { { "X-Spotify-Connection-Id", connectionId } });
}

SpclientResult Spclient::contextResolve(const std::string& uriOrUrl)
{
    std::string path;
    if (uriOrUrl.compare(0, 5, "hm://") == 0)
        path = "/" + uriOrUrl.substr(5);
    else
        path = "/context-resolve/v1/" + uriOrUrl;
    return request("GET", path, "", "", { { "Accept", "application/json" } });
}

SpclientResult Spclient::extendedMetadata(const std::vector<std::string>& uris)
{
    auto body = encodeExtendedMetadataRequest(uris);
    return request("POST", "/extended-metadata/v0/extended-metadata", std::string(body.begin(), body.end()), "application/x-protobuf",
        { { "Accept", "application/x-protobuf" } });
}

SpclientResult Spclient::collectionWrite(const std::vector<uint8_t>& body)
{
    return request("POST", "/collection/v2/write", std::string(body.begin(), body.end()), "application/vnd.collection-v2.spotify.proto",
        { { "Accept", "application/vnd.collection-v2.spotify.proto" } });
}

SpclientResult Spclient::collectionContains(const std::vector<uint8_t>& body)
{
    return request("POST", "/collection/v2/contains", std::string(body.begin(), body.end()), "application/vnd.collection-v2.spotify.proto",
        { { "Accept", "application/vnd.collection-v2.spotify.proto" } });
}

} // namespace App
