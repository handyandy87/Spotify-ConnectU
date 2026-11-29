// An HTTP client that answers from a table of URLs and keeps every request it got.

#pragma once

#include "HttpClient.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace App {

class FakeHttpClient : public HttpClient {
public:
    // The answer for a URL, whatever the method.
    void answer(const std::string& url, int status, const std::string& body)
    {
        HttpClientResponse response;
        response.status = status;
        response.body = body;
        m_answers[url] = response;
    }
    // No answer for the URL from now on, as when the network is down.
    void drop(const std::string& url) { m_answers.erase(url); }
    // Runs inside perform before the answer, as another thread would while a request is out.
    std::function<void(const HttpClientRequest&)> during;

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        m_requests.push_back(request);
        if (during)
            during(request);
        auto found = m_answers.find(request.url);
        if (found == m_answers.end()) {
            response = HttpClientResponse();
            response.error = "no answer for " + request.url;
            return false;
        }
        response = found->second;
        return true;
    }

    const std::vector<HttpClientRequest>& requests() const { return m_requests; }

private:
    std::map<std::string, HttpClientResponse> m_answers;
    std::vector<HttpClientRequest> m_requests;
};

} // namespace App
