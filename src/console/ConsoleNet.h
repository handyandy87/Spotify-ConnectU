// The Net.h sockets over the console's BSD sockets. Every wait is a select with the timeout, and
// nothing blocks past it, the name lookup before a connect included: it runs on a helper thread
// that the connect stops waiting for at the timeout.

#pragma once

#include "Net.h"

#include <functional>
#include <netinet/in.h>

namespace App {

class ConsoleUdpSocket : public UdpMulticastSocket {
public:
    ~ConsoleUdpSocket() override { close(); }
    bool open(uint16_t port) override;
    bool joinGroup(const std::string& group, const std::string& interfaceAddress) override;
    int receive(uint8_t* buffer, size_t capacity, Endpoint& from, uint32_t timeoutMs) override;
    bool sendTo(const Endpoint& to, const uint8_t* data, size_t size) override;
    void close() override;

private:
    int m_fd { -1 };
};

class ConsoleTcpStream : public TcpStream {
public:
    ConsoleTcpStream(int fd, Endpoint peer)
        : m_fd(fd)
        , m_peer(std::move(peer))
    {
    }
    ~ConsoleTcpStream() override { close(); }
    int read(uint8_t* buffer, size_t capacity, uint32_t timeoutMs) override;
    bool write(const uint8_t* data, size_t size) override;
    Endpoint peer() const override { return m_peer; }
    void close() override;
    void setWriteTimeout(uint32_t ms) override { m_writeTimeoutMs = ms; }

private:
    int m_fd;
    Endpoint m_peer;
    uint32_t m_writeTimeoutMs { 0 };
};

// Opens client sockets set up the way the engine's are: window scaling, SACK and the receive
// buffer asked for before the connect, since the window scale only goes out on the SYN.
// The name lookup is a function so a test can stall it. At most maxLookupThreads lookups are
// outstanding at once, stalled ones included; past that a connect fails at once. CONNECT_DNS_BOUND=0
// goes back to a lookup on the calling thread with no bound.
class ConsoleTcpConnector : public TcpConnector {
public:
    using Resolver = std::function<bool(const std::string& host, sockaddr_in& address)>;
    static constexpr int maxLookupThreads = 4;

    // Empty means getaddrinfo.
    Resolver resolver;
    std::function<void(const std::string&)> log;

    std::unique_ptr<TcpStream> connect(const std::string& host, uint16_t port, uint32_t timeoutMs, int receiveBuffer,
        std::string& error) override;
};

class ConsoleTcpListener : public TcpListener {
public:
    ~ConsoleTcpListener() override { close(); }
    bool listen(uint16_t port) override;
    uint16_t port() const override { return m_port; }
    std::unique_ptr<TcpStream> accept(uint32_t timeoutMs) override;
    void close() override;

private:
    int m_fd { -1 };
    uint16_t m_port { 0 };
};

} // namespace App
