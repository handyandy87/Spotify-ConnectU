#include "ConsoleNet.h"

#include "../../../webkit/port/Source/WebCore/platform/wiiu/SocketSetupWiiU.h"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace App {

namespace {

// True when the socket can be read before the timeout. On the console select only wakes for data
// that arrives while it waits, so every read takes what's already queued first.
bool readable(int fd, uint32_t timeoutMs)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    timeval wait { static_cast<time_t>(timeoutMs / 1000), static_cast<suseconds_t>((timeoutMs % 1000) * 1000) };
    return select(fd + 1, &set, nullptr, nullptr, &wait) > 0;
}

// True when the socket can be written before the timeout.
bool writable(int fd, uint32_t timeoutMs)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    timeval wait { static_cast<time_t>(timeoutMs / 1000), static_cast<suseconds_t>((timeoutMs % 1000) * 1000) };
    return select(fd + 1, nullptr, &set, nullptr, &wait) > 0;
}

bool setBlocking(int fd, bool blocking)
{
#ifdef __WIIU__
    int value = blocking ? 0 : 1;
    return setsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &value, sizeof(value)) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return false;
    return fcntl(fd, F_SETFL, blocking ? flags & ~O_NONBLOCK : flags | O_NONBLOCK) == 0;
#endif
}

Endpoint endpointOf(const sockaddr_in& address)
{
    char text[INET_ADDRSTRLEN] = { };
    inet_ntop(AF_INET, &address.sin_addr, text, sizeof(text));
    return { text, ntohs(address.sin_port) };
}

bool systemResolve(const std::string& host, sockaddr_in& address)
{
    addrinfo hints { };
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || !found)
        return false;
    address = *reinterpret_cast<sockaddr_in*>(found->ai_addr);
    freeaddrinfo(found);
    return true;
}

std::atomic<int> lookupThreads { 0 };

// What the caller and the helper share. The helper owns a reference, so the caller's stack is never
// touched after the caller leaves.
struct Lookup {
    ConsoleTcpConnector::Resolver resolver;
    std::string host;
    std::mutex mutex;
    std::condition_variable done;
    bool finished { false };
    bool found { false };
    sockaddr_in address { };
};

void* runLookup(void* arg)
{
    std::unique_ptr<std::shared_ptr<Lookup>> holder(static_cast<std::shared_ptr<Lookup>*>(arg));
    Lookup& lookup = **holder;
    sockaddr_in address { };
    bool ok = lookup.resolver(lookup.host, address);
    {
        std::lock_guard<std::mutex> lock(lookup.mutex);
        lookup.found = ok;
        lookup.address = address;
        lookup.finished = true;
    }
    lookup.done.notify_all();
    lookupThreads.fetch_sub(1);
    return nullptr;
}

bool wouldBlock()
{
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

bool bindAny(int fd, uint16_t port)
{
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in address { };
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);
    return bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
}

} // namespace

bool ConsoleUdpSocket::open(uint16_t port)
{
    close();
    m_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (m_fd < 0)
        return false;
    if (!bindAny(m_fd, port)) {
        close();
        return false;
    }
    return true;
}

bool ConsoleUdpSocket::joinGroup(const std::string& group, const std::string& interfaceAddress)
{
    ip_mreq request { };
    if (m_fd < 0 || inet_pton(AF_INET, group.c_str(), &request.imr_multiaddr) != 1)
        return false;
    if (interfaceAddress.empty())
        request.imr_interface.s_addr = htonl(INADDR_ANY);
    else if (inet_pton(AF_INET, interfaceAddress.c_str(), &request.imr_interface) != 1)
        return false;
    return setsockopt(m_fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &request, sizeof(request)) == 0;
}

int ConsoleUdpSocket::receive(uint8_t* buffer, size_t capacity, Endpoint& from, uint32_t timeoutMs)
{
    if (m_fd < 0)
        return -1;
    sockaddr_in sender { };
    socklen_t length = sizeof(sender);
    int got = recvfrom(m_fd, buffer, capacity, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&sender), &length);
    if (got < 0 && wouldBlock()) {
        if (!readable(m_fd, timeoutMs))
            return 0;
        length = sizeof(sender);
        got = recvfrom(m_fd, buffer, capacity, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&sender), &length);
        if (got < 0 && wouldBlock())
            return 0;
    }
    if (got < 0)
        return -1;
    from = endpointOf(sender);
    return got;
}

bool ConsoleUdpSocket::sendTo(const Endpoint& to, const uint8_t* data, size_t size)
{
    sockaddr_in address { };
    address.sin_family = AF_INET;
    address.sin_port = htons(to.port);
    if (m_fd < 0 || inet_pton(AF_INET, to.address.c_str(), &address.sin_addr) != 1)
        return false;
    return sendto(m_fd, data, size, 0, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == static_cast<ssize_t>(size);
}

void ConsoleUdpSocket::close()
{
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
}

int ConsoleTcpStream::read(uint8_t* buffer, size_t capacity, uint32_t timeoutMs)
{
    if (m_fd < 0)
        return -1;
    int got = recv(m_fd, buffer, capacity, MSG_DONTWAIT);
    if (got < 0 && wouldBlock()) {
        if (!readable(m_fd, timeoutMs))
            return 0;
        got = recv(m_fd, buffer, capacity, MSG_DONTWAIT);
        if (got < 0 && wouldBlock())
            return 0;
    }
    // 0 from recv is the other side closing.
    return got > 0 ? got : -1;
}

bool ConsoleTcpStream::write(const uint8_t* data, size_t size)
{
    size_t done = 0;
    while (m_fd >= 0 && done < size) {
        if (m_writeTimeoutMs && !writable(m_fd, m_writeTimeoutMs))
            return false;
        int sent = send(m_fd, data + done, size - done, 0);
        if (sent <= 0)
            return false;
        done += static_cast<size_t>(sent);
    }
    return done == size;
}

void ConsoleTcpStream::close()
{
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
}

std::unique_ptr<TcpStream> ConsoleTcpConnector::connect(const std::string& host, uint16_t port, uint32_t timeoutMs,
    int receiveBuffer, std::string& error)
{
    Resolver resolve = resolver ? resolver : Resolver(systemResolve);
    sockaddr_in address { };
    const char* bound = getenv("CONNECT_DNS_BOUND");
    if (bound && bound[0] == '0' && !bound[1]) {
        if (!resolve(host, address)) {
            error = "the name didn't resolve";
            return nullptr;
        }
    } else {
        if (lookupThreads.fetch_add(1) >= maxLookupThreads) {
            lookupThreads.fetch_sub(1);
            error = "too many name lookups still waiting";
            if (log)
                log("dns: " + host + " refused, " + std::to_string(maxLookupThreads) + " lookups already waiting");
            return nullptr;
        }
        auto lookup = std::make_shared<Lookup>();
        lookup->resolver = resolve;
        lookup->host = host;
        auto* handoff = new std::shared_ptr<Lookup>(lookup);
        pthread_t thread;
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        int started = pthread_create(&thread, &attributes, runLookup, handoff);
        pthread_attr_destroy(&attributes);
        if (started != 0) {
            delete handoff;
            lookupThreads.fetch_sub(1);
            error = "no thread for the name lookup";
            return nullptr;
        }
        std::unique_lock<std::mutex> lock(lookup->mutex);
        if (!lookup->done.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return lookup->finished; })) {
            if (log)
                log("dns: " + host + " gave up after " + std::to_string(timeoutMs) + " ms");
            error = "the name didn't resolve in time";
            return nullptr;
        }
        if (!lookup->found) {
            error = "the name didn't resolve";
            return nullptr;
        }
        address = lookup->address;
    }
    address.sin_port = htons(port);

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        error = "no socket, errno " + std::to_string(errno);
        return nullptr;
    }
    SocketSetup::apply(fd, receiveBuffer, false, nullptr);
    if (!setBlocking(fd, false)) {
        ::close(fd);
        error = "couldn't make the socket non-blocking";
        return nullptr;
    }
    int result = ::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
    if (result != 0 && errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EALREADY) {
        error = "connect refused, errno " + std::to_string(errno);
        ::close(fd);
        return nullptr;
    }
    if (result != 0) {
        if (!writable(fd, timeoutMs)) {
            error = "no answer in " + std::to_string(timeoutMs) + " ms";
            ::close(fd);
            return nullptr;
        }
        int failure = 0;
        socklen_t length = sizeof(failure);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &failure, &length) != 0 || failure) {
            error = "connect failed, error " + std::to_string(failure);
            ::close(fd);
            return nullptr;
        }
    }
    setBlocking(fd, true);
    return std::make_unique<ConsoleTcpStream>(fd, endpointOf(address));
}

bool ConsoleTcpListener::listen(uint16_t port)
{
    close();
    m_fd = socket(AF_INET, SOCK_STREAM, 0);
    // Non-blocking, so accept() can take a connection that's already waiting before select.
    if (m_fd < 0 || !bindAny(m_fd, port) || ::listen(m_fd, 4) != 0 || !setBlocking(m_fd, false)) {
        close();
        return false;
    }
    sockaddr_in bound { };
    socklen_t length = sizeof(bound);
    getsockname(m_fd, reinterpret_cast<sockaddr*>(&bound), &length);
    m_port = ntohs(bound.sin_port);
    return true;
}

std::unique_ptr<TcpStream> ConsoleTcpListener::accept(uint32_t timeoutMs)
{
    if (m_fd < 0)
        return nullptr;
    sockaddr_in sender { };
    socklen_t length = sizeof(sender);
    int fd = ::accept(m_fd, reinterpret_cast<sockaddr*>(&sender), &length);
    if (fd < 0 && wouldBlock()) {
        if (!readable(m_fd, timeoutMs))
            return nullptr;
        length = sizeof(sender);
        fd = ::accept(m_fd, reinterpret_cast<sockaddr*>(&sender), &length);
    }
    if (fd < 0)
        return nullptr;
    setBlocking(fd, true);
    return std::make_unique<ConsoleTcpStream>(fd, endpointOf(sender));
}

void ConsoleTcpListener::close()
{
    if (m_fd >= 0)
        ::close(m_fd);
    m_fd = -1;
    m_port = 0;
}

} // namespace App
