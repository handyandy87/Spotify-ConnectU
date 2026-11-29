// What the protocol code needs from sockets: UDP multicast, a TCP listener, a TCP stream and a way
// to open one to a server. Every wait takes a timeout, so a thread never sits in a call it can't
// leave.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace App {

struct Endpoint {
    // A dotted quad.
    std::string address;
    uint16_t port { 0 };
};

class UdpMulticastSocket {
public:
    virtual ~UdpMulticastSocket() = default;
    // Binds the port on every interface, with address reuse on since another responder can hold it.
    virtual bool open(uint16_t port) = 0;
    // Joins the group, a dotted quad, on the interface with that address, or on the one the system
    // picks (INADDR_ANY) when it's empty.
    virtual bool joinGroup(const std::string& group, const std::string& interfaceAddress) = 0;
    // Bytes received, 0 when the timeout ran out first, -1 on an error. from is the sender.
    virtual int receive(uint8_t* buffer, size_t capacity, Endpoint& from, uint32_t timeoutMs) = 0;
    // True when the whole datagram was sent.
    virtual bool sendTo(const Endpoint& to, const uint8_t* data, size_t size) = 0;
    virtual void close() = 0;
};

class TcpStream {
public:
    virtual ~TcpStream() = default;
    // Bytes read, 0 when the timeout ran out first, -1 on an error or when the other side closed.
    virtual int read(uint8_t* buffer, size_t capacity, uint32_t timeoutMs) = 0;
    // True when all of it was written.
    virtual bool write(const uint8_t* data, size_t size) = 0;
    virtual Endpoint peer() const = 0;
    virtual void close() = 0;
    // The longest write() waits for room to send, 0 for as long as it takes.
    virtual void setWriteTimeout(uint32_t) { }
};

class TcpConnector {
public:
    virtual ~TcpConnector() = default;
    // A stream to host:port, the name looked up first, set up with receiveBuffer bytes to receive
    // into (0 leaves the system's). Null when the name didn't resolve, nothing answered or
    // timeoutMs ran out, with error saying which.
    virtual std::unique_ptr<TcpStream> connect(const std::string& host, uint16_t port, uint32_t timeoutMs, int receiveBuffer,
        std::string& error)
        = 0;
};

// A TLS stream to a server, its certificate checked against the console's roots and the name.
// The stream reads and writes plain bytes; the encryption stays inside it.
class TlsConnector {
public:
    virtual ~TlsConnector() = default;
    // Null when the name didn't resolve, nothing answered, the handshake failed, the certificate
    // didn't check out or timeoutMs ran out, with error saying which.
    virtual std::unique_ptr<TcpStream> connect(const std::string& host, uint16_t port, uint32_t timeoutMs, std::string& error) = 0;
};

class TcpListener {
public:
    virtual ~TcpListener() = default;
    // Listens on the port, or on one the system picks for 0. False when it couldn't.
    virtual bool listen(uint16_t port) = 0;
    // The port it listens on, 0 before listen.
    virtual uint16_t port() const = 0;
    // The next connection, or null when the timeout ran out first or the listener is closed.
    virtual std::unique_ptr<TcpStream> accept(uint32_t timeoutMs) = 0;
    virtual void close() = 0;
};

} // namespace App
