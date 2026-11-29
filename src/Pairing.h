// The zeroconf pairing as one piece the app runs: a DH key, the device id, the HTTP server with the
// two calls and the mDNS announcement pointing at it, driving the state machine. start() takes it
// from Unpaired to Pairing and a good addUser from Pairing to Connecting; a bad one leaves it in
// Pairing with a line on the pairing screen saying so. The server keeps running after a login, so
// the phone sees the active user in getInfo.
//
// Everything runs on the thread that calls step().

#pragma once

#include "Clock.h"
#include "HttpServer.h"
#include "MdnsResponder.h"
#include "Net.h"
#include "Random.h"
#include "State.h"
#include "Storage.h"
#include "ZeroconfHandler.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace App {

class Pairing {
public:
    struct Options {
        // What the phone lists, from the config.
        std::string deviceName;
        // The console's IPv4 address for the A record.
        std::string address;
        // 0 lets the system pick; SRV carries it either way.
        uint16_t httpPort { 0 };
        // mDNS's own outside the tests.
        uint16_t mdnsPort { MdnsResponder::kPort };
        std::string mdnsGroup { MdnsResponder::kGroup };
        // Whether mDNS joins its group on the console's address rather than on INADDR_ANY.
        bool mdnsJoinOnAddress { false };
        // A fixed DH private key for the tests; empty takes one from random.
        std::vector<uint8_t> privateKey;
    };

    struct Callbacks {
        // The pairing screen's line.
        std::function<void(const std::string&)> pairingText;
        // The login from a good addUser; the callback may move it out.
        std::function<void(LoginMaterial&)> login;
        std::function<void(const std::string&)> log;
    };

    Pairing(UdpMulticastSocket&, TcpListener&, Clock&, Random&, Storage&, StateMachine&, Options, Callbacks);
    ~Pairing();

    // False when there was no random for the key or id, or the server couldn't listen. The mDNS
    // side failing to open is logged and isn't fatal, since a phone that has the address can still
    // pair.
    bool start();
    // Waits up to waitMs, split between the two sockets, and handles what came.
    void step(uint32_t waitMs);
    // Goodbye on mDNS, closes both, and back to Unpaired if no one paired.
    void stop();

    uint16_t httpPort() const { return m_http ? m_http->port() : 0; }
    const std::string& deviceId() const { return m_deviceId; }
    const std::string& path() const { return m_info.path; }
    const MdnsResponder* responder() const { return m_mdns.get(); }
    // Whether mDNS has claimed its names, or won't, since its socket didn't open.
    bool findable() const;
    // Eager mDNS announcing while nothing is signed in, and a new address after a link change.
    void setEager(bool eager);
    void setAddress(const std::string& address);
    const HttpServer* server() const { return m_http.get(); }
    std::string pairingText() const { return m_text; }

private:
    void setText(const std::string&);
    void log(const std::string&);

    UdpMulticastSocket& m_udp;
    TcpListener& m_listener;
    Clock& m_clock;
    Random& m_random;
    Storage& m_storage;
    StateMachine& m_machine;
    Options m_options;
    Callbacks m_callbacks;
    DiffieHellman m_dh;
    std::string m_deviceId;
    ZeroconfInfo m_info;
    std::unique_ptr<ZeroconfHandler> m_handler;
    std::unique_ptr<HttpServer> m_http;
    std::unique_ptr<MdnsResponder> m_mdns;
    std::string m_text;
    bool m_mdnsUp { false };
};

} // namespace App
