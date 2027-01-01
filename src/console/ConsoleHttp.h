// HttpClient over curl, which the engine links, with its roots from the app's ca-bundle.crt. One
// easy handle for the client's life, so its connections stay open between requests and curl parses
// the roots once rather than for each request. A request that comes in while another is out takes
// a handle of its own for the one call. curl_global_init has to have run before the first request,
// and the app's main calls it before any thread starts.

#pragma once

#include "HttpClient.h"

#include <atomic>
#include <mutex>

namespace App {

// The roots: curl's Mozilla bundle that the engine's fetch.sh gets, shipped in the wuhb's content.
inline constexpr const char* kCaBundle = "/vol/content/ca-bundle.crt";

class ConsoleHttpClient : public HttpClient {
public:
    // A CDN client opens its sockets with the 128 KiB receive window SocketSetupWiiU.h gives
    // players, and keeps two connections. A plain one keeps four.
    explicit ConsoleHttpClient(bool cdn = false);
    ~ConsoleHttpClient() override;
    ConsoleHttpClient(const ConsoleHttpClient&) = delete;
    ConsoleHttpClient& operator=(const ConsoleHttpClient&) = delete;

    bool perform(const HttpClientRequest&, HttpClientResponse&) override;
    // Ends every request that has no cancel of its own once it's true, the one that's out included.
    // Null for none. It has to outlive the client's requests.
    void setCancel(const std::atomic<bool>* cancel) { m_cancel = cancel; }

private:
    bool m_cdn { false };
    std::mutex m_lock;
    void* m_kept { nullptr };
    std::atomic<const std::atomic<bool>*> m_cancel { nullptr };
};

} // namespace App
