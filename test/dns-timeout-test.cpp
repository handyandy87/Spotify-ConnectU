// The connector's name lookup against a resolver the test stalls: an answer in time connects, a stall
// gives up at the bound, and stalled lookups stop at the cap.
#include "check.h"
#include "console/ConsoleNet.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <thread>
#include <unistd.h>

using namespace App;

namespace {

std::atomic<bool> release { false };
std::atomic<int> entered { 0 };

long long elapsedMs(std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since).count();
}

} // namespace

int main()
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in local { };
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(listener, reinterpret_cast<sockaddr*>(&local), sizeof(local));
    listen(listener, 4);
    socklen_t length = sizeof(local);
    getsockname(listener, reinterpret_cast<sockaddr*>(&local), &length);
    uint16_t port = ntohs(local.sin_port);

    std::string lastLog;
    ConsoleTcpConnector connector;
    connector.log = [&](const std::string& line) { lastLog = line; };

    connector.resolver = [&](const std::string&, sockaddr_in& address) {
        address = local;
        return true;
    };
    std::string error;
    auto stream = connector.connect("fast.test", port, 500, 0, error);
    check(stream != nullptr, "an answer in time connects", error);
    stream.reset();

    connector.resolver = [&](const std::string&, sockaddr_in&) {
        ++entered;
        while (!release)
            usleep(5000);
        return false;
    };
    auto start = std::chrono::steady_clock::now();
    stream = connector.connect("stalled.test", port, 300, 0, error);
    long long took = elapsedMs(start);
    check(!stream && error == "the name didn't resolve in time", "a stalled lookup gives up", error);
    check(took >= 250 && took < 700, "and does it within the bound plus slack", std::to_string(took) + " ms");
    check(lastLog.find("gave up") != std::string::npos, "and logs a line", lastLog);

    for (int i = 0; i < 10; ++i)
        connector.connect("stalled.test", port, 20, 0, error);
    check(entered <= ConsoleTcpConnector::maxLookupThreads, "stalled lookups stop at the cap",
        std::to_string(entered) + " started");
    check(error == "too many name lookups still waiting", "and the next one is refused", error);

    release = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    connector.resolver = [&](const std::string&, sockaddr_in& address) {
        address = local;
        return true;
    };
    stream = connector.connect("again.test", port, 500, 0, error);
    check(stream != nullptr, "lookups work again once the stalled ones return");

    close(listener);
    return failures ? 1 : 0;
}
