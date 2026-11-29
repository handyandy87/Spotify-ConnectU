#include "ConsoleTls.h"

#include "ClientId.h"
#include "ConsoleHttp.h"

#include <curl/curl.h>
#include <sys/select.h>

namespace App {

namespace {

bool waitFor(curl_socket_t socket, bool forWrite, uint32_t timeoutMs)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(socket, &set);
    timeval wait { static_cast<time_t>(timeoutMs / 1000), static_cast<suseconds_t>((timeoutMs % 1000) * 1000) };
    return select(socket + 1, forWrite ? nullptr : &set, forWrite ? &set : nullptr, nullptr, &wait) > 0;
}

class ConsoleTlsStream : public TcpStream {
public:
    ConsoleTlsStream(CURL* curl, curl_socket_t socket, Endpoint peer)
        : m_curl(curl)
        , m_socket(socket)
        , m_peer(std::move(peer))
    {
    }
    ~ConsoleTlsStream() override { close(); }

    int read(uint8_t* buffer, size_t capacity, uint32_t timeoutMs) override
    {
        if (!m_curl)
            return -1;
        // curl can hold decrypted bytes the socket no longer shows, so it is asked first.
        for (int round = 0; round < 2; ++round) {
            size_t got = 0;
            CURLcode result = curl_easy_recv(m_curl, buffer, capacity, &got);
            if (result == CURLE_OK)
                return got ? static_cast<int>(got) : -1;
            if (result != CURLE_AGAIN)
                return -1;
            if (round || !waitFor(m_socket, false, timeoutMs))
                return 0;
        }
        return 0;
    }

    bool write(const uint8_t* data, size_t size) override
    {
        while (m_curl && size) {
            size_t sent = 0;
            CURLcode result = curl_easy_send(m_curl, data, size, &sent);
            if (result == CURLE_AGAIN) {
                if (!waitFor(m_socket, true, m_writeTimeoutMs ? m_writeTimeoutMs : 30000))
                    return false;
                continue;
            }
            if (result != CURLE_OK)
                return false;
            data += sent;
            size -= sent;
        }
        return m_curl != nullptr;
    }

    Endpoint peer() const override { return m_peer; }

    void close() override
    {
        if (m_curl)
            curl_easy_cleanup(m_curl);
        m_curl = nullptr;
    }

    void setWriteTimeout(uint32_t ms) override { m_writeTimeoutMs = ms; }

private:
    CURL* m_curl;
    curl_socket_t m_socket;
    Endpoint m_peer;
    uint32_t m_writeTimeoutMs { 5000 };
};

} // namespace

std::unique_ptr<TcpStream> ConsoleTlsConnector::connect(const std::string& host, uint16_t port, uint32_t timeoutMs, std::string& error)
{
    CURL* curl = curl_easy_init();
    if (!curl) {
        error = "no curl handle";
        return nullptr;
    }
    std::string url = "https://" + host + ":" + std::to_string(port) + "/";
    std::string agent = clientVersionString();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(timeoutMs));
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(timeoutMs));
    curl_easy_setopt(curl, CURLOPT_CAINFO, kCaBundle);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent.c_str());
    // The WebSocket upgrade is HTTP/1.1 only.
    curl_easy_setopt(curl, CURLOPT_SSL_ENABLE_ALPN, 0L);
    CURLcode result = curl_easy_perform(curl);
    if (result != CURLE_OK) {
        error = curl_easy_strerror(result);
        curl_easy_cleanup(curl);
        return nullptr;
    }
    curl_socket_t socket = CURL_SOCKET_BAD;
    if (curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &socket) != CURLE_OK || socket == CURL_SOCKET_BAD) {
        error = "no socket after the connect";
        curl_easy_cleanup(curl);
        return nullptr;
    }
    // The connect-only transfer is done: the whole-transfer timeout must not end the stream later.
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 0L);
    char* ip = nullptr;
    long remotePort = 0;
    Endpoint peer;
    if (curl_easy_getinfo(curl, CURLINFO_PRIMARY_IP, &ip) == CURLE_OK && ip)
        peer.address = ip;
    if (curl_easy_getinfo(curl, CURLINFO_PRIMARY_PORT, &remotePort) == CURLE_OK)
        peer.port = static_cast<uint16_t>(remotePort);
    return std::make_unique<ConsoleTlsStream>(curl, socket, peer);
}

} // namespace App
