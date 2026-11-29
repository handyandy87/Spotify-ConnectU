// spclient, the service's HTTPS API, and where it and the dealer are: apresolve's "dealer" and
// "spclient" lists, asked for once a run, with dealer.spotify.com and spclient.wg.spotify.com when
// the answer is missing or useless. Port 443 entries come first.
//
// Every spclient call carries the login5 token as a bearer. A 401 gets a new token and one more
// try. Nothing in a URL, header or body goes to the log; the log gets the path's first segment,
// the status and lengths.
#pragma once

#include "ApResolve.h"
#include "HttpClient.h"
#include "Login5.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace App {

inline constexpr const char* kServiceResolveUrl = "https://apresolve.spotify.com/?type=dealer&type=spclient";
inline const ApAddress kFallbackDealer = { "dealer.spotify.com", 443 };
inline const ApAddress kFallbackSpclient = { "spclient.wg.spotify.com", 443 };
constexpr uint32_t kSpclientTimeoutMs = 10000;

// The "dealer" and "spclient" entries of an apresolve answer, in the order to try. False when the
// text isn't a JSON object.
bool parseServiceResolve(const std::string& json, std::vector<ApAddress>& dealers, std::vector<ApAddress>& spclients);

class ServiceResolver {
public:
    explicit ServiceResolver(HttpClient&);
    ApAddress dealer();
    ApAddress spclient();
    // The current one failed: the next one comes up, and after the last the list is asked for
    // again.
    void dealerFailed();
    void spclientFailed();
    bool fromService() const { return m_fromService; }
    void setLog(std::function<void(const std::string&)> log) { m_log = std::move(log); }

private:
    void fetch();

    HttpClient& m_http;
    std::vector<ApAddress> m_dealers;
    std::vector<ApAddress> m_spclients;
    size_t m_dealerAt { 0 };
    size_t m_spclientAt { 0 };
    bool m_fetched { false };
    bool m_fromService { false };
    std::function<void(const std::string&)> m_log;
};

struct SpclientResult {
    // 0 when no answer came.
    int status { 0 };
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;
    // The token was refused even after a new one, or none could be had.
    bool tokenRefused { false };
    bool tokenUnavailable { false };

    bool ok() const { return status >= 200 && status < 300; }
    std::string header(const char* name) const;
};

class Spclient {
public:
    using TokenSource = std::function<TokenProvider::Result(std::string& token, bool force)>;

    Spclient(HttpClient&, ServiceResolver&, TokenSource);

    // path starts with "/". contentType empty sends no body type.
    SpclientResult request(const std::string& method, const std::string& path, const std::string& body, const std::string& contentType,
        const std::vector<std::pair<std::string, std::string>>& headers = { });

    SpclientResult putState(const std::string& deviceId, const std::string& connectionId, const std::vector<uint8_t>& body);
    // A context uri ("spotify:playlist:...") or a page url ("hm://..."), as context-resolve takes it.
    SpclientResult contextResolve(const std::string& uriOrUrl);
    SpclientResult extendedMetadata(const std::vector<std::string>& uris);
    SpclientResult collectionWrite(const std::vector<uint8_t>& body);
    SpclientResult collectionContains(const std::vector<uint8_t>& body);

    int requests() const { return m_requests; }
    void setLog(std::function<void(const std::string&)> log) { m_log = std::move(log); }

private:
    void log(const std::string&);

    HttpClient& m_http;
    ServiceResolver& m_resolver;
    TokenSource m_token;
    int m_requests { 0 };
    std::function<void(const std::string&)> m_log;
};

} // namespace App
