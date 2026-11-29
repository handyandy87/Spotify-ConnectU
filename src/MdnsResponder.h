// An mDNS responder for one DNS-SD service: PTR for the service type (and for the type list under
// _services._dns-sd._udp), SRV and TXT for the instance, A for the host. It follows RFC 6762's
// rules as far as a single service needs:
//   - three probes 250 ms apart before claiming the names, and a new name ("Name (2)" and on) when
//     another host already answers for one;
//   - two announcements a second apart, then one every kReannounceMs; while eager, the gaps double
//     from 2 s up to kEagerReannounceMs instead, so a phone that missed the first ones finds it soon;
//   - setAddress() takes a new address after a link change and announces again from the start;
//   - answers multicast, or unicast when the question asks for that, and unicast with the query's
//     id, the question and a 10 s TTL to a resolver that doesn't send from port 5353;
//   - known answers in a query, with at least half their TTL left, are left out of the answer;
//   - no record multicast twice within a second, except a probe defense;
//   - goodbye packets (TTL 0) on stop.
// Simultaneous probes for the same name aren't tie-broken: both hosts would carry on.
//
// It runs on whatever thread calls step(); nothing in it is shared.

#pragma once

#include "Clock.h"
#include "Dns.h"
#include "Net.h"
#include "Random.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace App {

struct MdnsService {
    // The instance's own label, which is what a browser shows: "Nintendo Wii U".
    std::string instance;
    // The service type without .local: "_spotify-connect._tcp".
    std::string type;
    // The host's label without .local.
    std::string host;
    // The host's IPv4 address, a dotted quad.
    std::string address;
    uint16_t port { 0 };
    std::vector<std::string> txt;
};

class MdnsResponder {
public:
    static constexpr uint16_t kPort = 5353;
    static constexpr const char* kGroup = "224.0.0.251";
    static constexpr uint32_t kHostTtl = 120;
    static constexpr uint32_t kOtherTtl = 4500;
    static constexpr uint32_t kLegacyTtl = 10;
    static constexpr uint64_t kReannounceMs = 100000;
    static constexpr uint64_t kEagerReannounceMs = 30000;
    // How many senders get a line for their first query.
    static constexpr size_t kLoggedSenders = 8;

    struct Stats {
        // Every datagram the socket gave, ours looped back included, and how many were responses.
        unsigned datagrams { 0 };
        unsigned responses { 0 };
        unsigned queries { 0 };
        unsigned answered { 0 };
        unsigned suppressed { 0 };
        unsigned rateLimited { 0 };
        unsigned malformed { 0 };
        unsigned conflicts { 0 };
        unsigned announcements { 0 };
    };

    using Log = std::function<void(const std::string&)>;

    // port and group are mDNS's own outside the tests.
    MdnsResponder(UdpMulticastSocket&, Clock&, Random&, MdnsService, uint16_t port = kPort, std::string group = kGroup);

    // Opens the socket, joins the group and starts probing. False when the socket couldn't.
    bool start();
    // Waits up to waitMs for a packet, answers it and runs whatever probe or announcement is due.
    void step(uint32_t waitMs);
    // Says goodbye and closes the socket.
    void stop();

    void setLog(Log log) { m_log = std::move(log); }
    // Eager announcing, for while no account is signed in.
    void setEager(bool eager);
    // A new address for the A record, announced from the first announcement again. With joinOnAddress
    // on, the group is joined again on it.
    void setAddress(const std::string& address);
    // Joins the group on the service's own address rather than on INADDR_ANY, falling back to
    // INADDR_ANY when that join fails. Set before start().
    void setJoinOnAddress(bool on) { m_joinOnAddress = on; }
    // Whether the names are claimed, so the service can be found.
    bool announced() const { return m_phase == Phase::Announced; }
    const std::string& instance() const { return m_service.instance; }
    const Stats& stats() const { return m_stats; }

    // Handles one packet as step() would, for the tests and the fuzzer.
    void handlePacket(const uint8_t* data, size_t size, const Endpoint& from);

private:
    enum class Phase { Stopped, Probing, Announced };
    // Which of our records, for the rate limit.
    enum Which { ServicesPtr, Ptr, Srv, Txt, A, kRecordCount };

    std::string serviceName() const;
    std::string instanceName() const;
    std::string hostName() const;
    Dns::Record record(Which) const;
    void send(const Dns::Message&, const Endpoint&);
    void sendProbe();
    void announce(uint32_t ttl);
    void handleQuery(const Dns::Message&, const Endpoint& from);
    void handleResponse(const Dns::Message&);
    void rename();
    void log(const std::string& line);
    void join();

    UdpMulticastSocket& m_socket;
    Clock& m_clock;
    Random& m_random;
    MdnsService m_service;
    std::string m_baseInstance;
    uint16_t m_port;
    std::string m_group;
    Log m_log;
    Phase m_phase { Phase::Stopped };
    int m_probesSent { 0 };
    int m_announcementsSent { 0 };
    int m_renames { 0 };
    uint64_t m_nextTimer { 0 };
    bool m_eager { false };
    bool m_joinOnAddress { false };
    std::vector<std::string> m_senders;
    uint64_t m_lastMulticast[kRecordCount] { };
    Stats m_stats;
};

} // namespace App
