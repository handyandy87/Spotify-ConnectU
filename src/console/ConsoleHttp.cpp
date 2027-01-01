#include "ConsoleHttp.h"

#include "AppName.h"
#include "ClientId.h"
#include "../../WebCore/platform/wiiu/SocketSetupWiiU.h"

#include <curl/curl.h>
#include <mutex>

namespace App {

namespace {

// More than any answer the app asks for; past it the transfer stops.
constexpr size_t kMaxBody = 1024 * 1024;

// The idle connections the plain client keeps, a few hosts' worth. The console gives a process about
// 32 sockets.
constexpr long kPlainConnections = 4;

size_t onBody(char* data, size_t size, size_t count, void* user)
{
    auto* response = static_cast<HttpClientResponse*>(user);
    size_t bytes = size * count;
    if (response->body.size() + bytes > kMaxBody)
        return 0;
    response->body.append(data, bytes);
    return bytes;
}

size_t onHeader(char* data, size_t size, size_t count, void* user)
{
    auto* response = static_cast<HttpClientResponse*>(user);
    size_t bytes = size * count;
    std::string line(data, bytes);
    // A new status line starts the headers over, after a redirect or a 100 Continue.
    if (line.compare(0, 5, "HTTP/") == 0)
        response->headers.clear();
    auto colon = line.find(':');
    if (colon != std::string::npos) {
        size_t start = colon + 1;
        while (start < line.size() && line[start] == ' ')
            ++start;
        size_t end = line.size();
        while (end > start && (line[end - 1] == '\r' || line[end - 1] == '\n'))
            --end;
        response->headers.emplace_back(line.substr(0, colon), line.substr(start, end - start));
    }
    return bytes;
}

// A CDN socket, before it connects.
int setUpCdnSocket(void*, curl_socket_t socket, curlsocktype)
{
    SocketSetup::setUpPlayerSocket(socket, -1, nullptr);
    return CURL_SOCKOPT_OK;
}

#ifdef __WIIU__
int closeCdnSocket(void*, curl_socket_t socket)
{
    return SocketSetup::close(socket);
}
#endif

// Nonzero makes curl give up.
int onProgress(void* cancel, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    return static_cast<const std::atomic<bool>*>(cancel)->load() ? 1 : 0;
}

} // namespace

ConsoleHttpClient::ConsoleHttpClient(bool cdn)
    : m_cdn(cdn)
{
}

ConsoleHttpClient::~ConsoleHttpClient()
{
    if (m_kept)
        curl_easy_cleanup(static_cast<CURL*>(m_kept));
}

bool ConsoleHttpClient::perform(const HttpClientRequest& request, HttpClientResponse& response)
{
    response = HttpClientResponse();
    // A second request that comes in while one is out gets a handle of its own for the one call.
    std::unique_lock<std::mutex> locker(m_lock, std::try_to_lock);
    bool kept = locker.owns_lock();
    CURL* curl = kept ? static_cast<CURL*>(m_kept) : nullptr;
    if (curl)
        curl_easy_reset(curl);
    else
        curl = curl_easy_init();
    if (!curl) {
        response.error = "no curl handle";
        return false;
    }
    if (kept)
        m_kept = curl;
    if (m_cdn) {
        curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, setUpCdnSocket);
#ifdef __WIIU__
        curl_easy_setopt(curl, CURLOPT_CLOSESOCKETFUNCTION, closeCdnSocket);
#endif
        curl_easy_setopt(curl, CURLOPT_MAXCONNECTS, 2L);
    } else
        curl_easy_setopt(curl, CURLOPT_MAXCONNECTS, kPlainConnections);
    std::string agent = clientVersionString();
    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeoutMs));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(request.timeoutMs));
    curl_easy_setopt(curl, CURLOPT_CAINFO, kCaBundle);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, onHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response);
    if (request.method != "GET")
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    if (!request.body.empty()) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
    }
    if (const std::atomic<bool>* cancel = request.cancel ? request.cancel : m_cancel.load()) {
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(cancel));
    }
    std::string range;
    if (request.rangeLast) {
        range = std::to_string(request.rangeFirst) + "-" + std::to_string(request.rangeLast);
        curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    }
    curl_slist* headers = nullptr;
    for (auto& header : request.headers)
        headers = curl_slist_append(headers, (header.first + ": " + header.second).c_str());
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);
    if (!kept)
        curl_easy_cleanup(curl);
    if (result != CURLE_OK) {
        response.status = 0;
        response.body.clear();
        response.error = curl_easy_strerror(result);
        return false;
    }
    response.status = static_cast<int>(status);
    return true;
}

} // namespace App
