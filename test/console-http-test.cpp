// ConsoleHttpClient on the Mac, against a server on the loopback that counts the connections it
// accepts: the plain client keeps its connection between requests like the CDN one does, and a
// request that comes in while another is out still gets its answer.
#include "check.h"
#include "console/ConsoleHttp.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <curl/curl.h>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

// Answers each request with 200 and "ok" after the delay, and keeps the connection for the next.
class Server {
public:
    explicit Server(int delayMs = 0)
        : m_delayMs(delayMs)
    {
        m_listener = socket(AF_INET, SOCK_STREAM, 0);
        int on = 1;
        setsockopt(m_listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
        sockaddr_in address { };
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(m_listener, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        socklen_t length = sizeof(address);
        getsockname(m_listener, reinterpret_cast<sockaddr*>(&address), &length);
        m_port = ntohs(address.sin_port);
        listen(m_listener, 8);
        m_accepter = std::thread([this] { accepting(); });
    }

    ~Server()
    {
        m_quit = true;
        m_accepter.join();
        for (auto& thread : m_clients)
            thread.join();
        close(m_listener);
    }

    std::string url() const { return "http://127.0.0.1:" + std::to_string(m_port) + "/x"; }
    int accepted() const { return m_accepted; }

private:
    void accepting()
    {
        while (!m_quit) {
            pollfd waiting { m_listener, POLLIN, 0 };
            if (poll(&waiting, 1, 20) <= 0)
                continue;
            int client = accept(m_listener, nullptr, nullptr);
            if (client < 0)
                continue;
            ++m_accepted;
            m_clients.emplace_back([this, client] { serving(client); });
        }
    }

    void serving(int client)
    {
        std::string pending;
        while (!m_quit) {
            pollfd waiting { client, POLLIN, 0 };
            if (poll(&waiting, 1, 20) <= 0)
                continue;
            char chunk[2048];
            ssize_t got = recv(client, chunk, sizeof(chunk), 0);
            if (got <= 0)
                break;
            pending.append(chunk, static_cast<size_t>(got));
            size_t end;
            while ((end = pending.find("\r\n\r\n")) != std::string::npos) {
                pending.erase(0, end + 4);
                if (m_delayMs)
                    std::this_thread::sleep_for(std::chrono::milliseconds(m_delayMs));
                static const char answer[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
                send(client, answer, sizeof(answer) - 1, 0);
            }
        }
        close(client);
    }

    int m_delayMs { 0 };
    int m_listener { -1 };
    int m_port { 0 };
    std::atomic<bool> m_quit { false };
    std::atomic<int> m_accepted { 0 };
    std::thread m_accepter;
    std::vector<std::thread> m_clients;
};

bool get(App::ConsoleHttpClient& client, const std::string& url, std::string* body = nullptr)
{
    App::HttpClientRequest request;
    request.url = url;
    request.timeoutMs = 5000;
    App::HttpClientResponse response;
    bool ok = client.perform(request, response) && response.status == 200;
    if (body)
        *body = response.body;
    return ok;
}

} // namespace

int main()
{
    signal(SIGPIPE, SIG_IGN);
    curl_global_init(CURL_GLOBAL_DEFAULT);

    {
        Server server;
        App::ConsoleHttpClient plain;
        std::string body;
        check(get(plain, server.url(), &body) && body == "ok", "the plain client gets an answer");
        check(get(plain, server.url()), "and a second");
        check(server.accepted() == 1, "the plain client's two requests share one connection");
    }
    {
        Server server;
        App::ConsoleHttpClient cdn(true);
        check(get(cdn, server.url()) && get(cdn, server.url()), "the CDN client gets two answers");
        check(server.accepted() == 1, "the CDN client's two requests share one connection");
    }
    {
        // The first request is still out when the second comes in, so the second takes a handle of its own.
        Server server(300);
        App::ConsoleHttpClient plain;
        bool first = false;
        std::thread other([&] { first = get(plain, server.url()); });
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        bool second = get(plain, server.url());
        other.join();
        check(first && second, "two requests at once both get their answers");
        check(server.accepted() == 2, "and use a connection each");
        check(get(plain, server.url()) && server.accepted() == 2, "the client's own connection is still there after");
    }
    {
        Server server(3000);
        App::ConsoleHttpClient plain;
        std::atomic<bool> cancel { false };
        App::HttpClientRequest request;
        request.url = server.url();
        plain.setCancel(&cancel);
        App::HttpClientResponse response;
        bool answered = true;
        auto started = std::chrono::steady_clock::now();
        std::thread other([&] { answered = plain.perform(request, response); });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        cancel = true;
        other.join();
        check(!answered && !response.status, "a canceled request ends with no answer");
        check(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(2500), "and before the server would have answered");
        plain.setCancel(nullptr);
        request.cancel = &cancel;
        started = std::chrono::steady_clock::now();
        check(!plain.perform(request, response) && std::chrono::steady_clock::now() - started < std::chrono::milliseconds(2500),
            "a request's own cancel ends it too");
        request.cancel = nullptr;
        check(plain.perform(request, response) && response.status == 200, "with neither it gets its answer");
    }

    printf(failures ? "console-http-test: %d failed\n" : "console-http-test: ok\n", failures);
    return failures ? 1 : 0;
}
