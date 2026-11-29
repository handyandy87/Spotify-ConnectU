// Sockets that talk through queues the test fills and reads.

#pragma once

#include "Net.h"

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace App {

class FakeUdpSocket : public UdpMulticastSocket {
public:
    struct Datagram {
        Endpoint peer;
        std::string data;
    };

    bool open(uint16_t port) override
    {
        m_port = port;
        m_open = true;
        return true;
    }
    bool joinGroup(const std::string& group, const std::string& interfaceAddress) override
    {
        if (!m_open || (!interfaceAddress.empty() && interfaceAddress == refuseInterface))
            return false;
        m_groups.push_back(group);
        m_interfaces.push_back(interfaceAddress);
        return true;
    }
    // A join on this interface address fails.
    std::string refuseInterface;
    int receive(uint8_t* buffer, size_t capacity, Endpoint& from, uint32_t) override
    {
        if (!m_open)
            return -1;
        if (m_incoming.empty())
            return 0;
        auto datagram = std::move(m_incoming.front());
        m_incoming.pop_front();
        size_t size = datagram.data.size() < capacity ? datagram.data.size() : capacity;
        for (size_t i = 0; i < size; ++i)
            buffer[i] = static_cast<uint8_t>(datagram.data[i]);
        from = datagram.peer;
        return static_cast<int>(size);
    }
    bool sendTo(const Endpoint& to, const uint8_t* data, size_t size) override
    {
        if (!m_open)
            return false;
        m_sent.push_back({ to, std::string(reinterpret_cast<const char*>(data), size) });
        return true;
    }
    void close() override { m_open = false; }

    // For the test.
    void deliver(const Endpoint& from, const std::string& data) { m_incoming.push_back({ from, data }); }
    const std::vector<Datagram>& sent() const { return m_sent; }
    const std::vector<std::string>& groups() const { return m_groups; }
    // The interface address of each join, empty for any.
    const std::vector<std::string>& interfaces() const { return m_interfaces; }
    uint16_t port() const { return m_port; }
    bool isOpen() const { return m_open; }

private:
    std::deque<Datagram> m_incoming;
    std::vector<Datagram> m_sent;
    std::vector<std::string> m_groups;
    std::vector<std::string> m_interfaces;
    uint16_t m_port { 0 };
    bool m_open { false };
};

class FakeTcpStream : public TcpStream {
public:
    explicit FakeTcpStream(Endpoint peer = { "192.0.2.1", 40000 })
        : m_peer(std::move(peer))
    {
    }

    int read(uint8_t* buffer, size_t capacity, uint32_t) override
    {
        if (m_closed)
            return -1;
        if (m_incoming.empty())
            return 0;
        size_t size = m_incoming.size() < capacity ? m_incoming.size() : capacity;
        for (size_t i = 0; i < size; ++i)
            buffer[i] = static_cast<uint8_t>(m_incoming[i]);
        m_incoming.erase(0, size);
        return static_cast<int>(size);
    }
    bool write(const uint8_t* data, size_t size) override
    {
        if (m_closed)
            return false;
        m_written.append(reinterpret_cast<const char*>(data), size);
        return true;
    }
    Endpoint peer() const override { return m_peer; }
    void close() override { m_closed = true; }

    // For the test.
    void feed(const std::string& data) { m_incoming += data; }
    const std::string& written() const { return m_written; }
    bool closed() const { return m_closed; }

private:
    Endpoint m_peer;
    std::string m_incoming;
    std::string m_written;
    bool m_closed { false };
};

// Hands out whatever stream the test's function makes for a host and port, and keeps every attempt.
// A null stream is a server that didn't answer.
class FakeTcpConnector : public TcpConnector {
public:
    struct Attempt {
        std::string host;
        uint16_t port;
        uint32_t timeoutMs;
        int receiveBuffer;
    };
    using Factory = std::function<std::unique_ptr<TcpStream>(const std::string& host, uint16_t port)>;

    explicit FakeTcpConnector(Factory factory = nullptr)
        : m_factory(std::move(factory))
    {
    }
    void setFactory(Factory factory) { m_factory = std::move(factory); }

    std::unique_ptr<TcpStream> connect(const std::string& host, uint16_t port, uint32_t timeoutMs, int receiveBuffer,
        std::string& error) override
    {
        m_attempts.push_back({ host, port, timeoutMs, receiveBuffer });
        auto stream = m_factory ? m_factory(host, port) : nullptr;
        if (!stream)
            error = "no answer";
        return stream;
    }

    const std::vector<Attempt>& attempts() const { return m_attempts; }

private:
    Factory m_factory;
    std::vector<Attempt> m_attempts;
};

class FakeTcpListener : public TcpListener {
public:
    bool listen(uint16_t port) override
    {
        m_port = port ? port : 49152;
        m_open = true;
        return true;
    }
    uint16_t port() const override { return m_port; }
    std::unique_ptr<TcpStream> accept(uint32_t) override
    {
        if (!m_open || m_pending.empty())
            return nullptr;
        auto stream = std::move(m_pending.front());
        m_pending.pop_front();
        return stream;
    }
    void close() override { m_open = false; }

    // For the test.
    void connect(std::unique_ptr<TcpStream> stream) { m_pending.push_back(std::move(stream)); }

private:
    std::deque<std::unique_ptr<TcpStream>> m_pending;
    uint16_t m_port { 0 };
    bool m_open { false };
};

} // namespace App
