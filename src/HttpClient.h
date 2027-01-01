// An HTTP or HTTPS request and its answer, with curl behind it on the console.

#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace App {

struct HttpClientRequest {
    std::string method { "GET" };
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    uint32_t timeoutMs { 15000 };
    // A Range of bytes from first to last, both included, when last isn't 0.
    uint64_t rangeFirst { 0 };
    uint64_t rangeLast { 0 };
    // Ends the request early once it's true, when it isn't null. It has to outlive the request.
    const std::atomic<bool>* cancel { nullptr };
};

struct HttpClientResponse {
    // 0 when no answer came.
    int status { 0 };
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    // What went wrong when status is 0, empty otherwise.
    std::string error;
};

class HttpClient {
public:
    virtual ~HttpClient() = default;
    // Blocks until the answer or the timeout. False when no answer came, with response.error set.
    virtual bool perform(const HttpClientRequest&, HttpClientResponse&) = 0;
};

} // namespace App
