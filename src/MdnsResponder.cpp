#include "MdnsResponder.h"

#include <algorithm>
#include <arpa/inet.h>

namespace App {

namespace {

constexpr const char* kServicesName = "_services._dns-sd._udp.local";
constexpr uint64_t kProbeGapMs = 250;
constexpr uint64_t kAnnounceGapMs = 1000;
constexpr uint64_t kRateLimitMs = 1000;
// After this many renames the probes slow to one every 5 s, as RFC 6762 asks after 15 conflicts.
constexpr int kFastRenames = 10;
constexpr size_t kMaxPacket = 9000;

const char* typeName(uint16_t type)
{
    switch (type) {
    case Dns::A: return "A";
    case Dns::PTR: return "PTR";
    case Dns::TXT: return "TXT";
    case Dns::AAAA: return "AAAA";
    case Dns::SRV: return "SRV";
    case Dns::ANY: return "ANY";
    default: return "other";
    }
}

bool asks(const Dns::Question& question, uint16_t type)
{
    return (question.klass == Dns::kClassIn || question.klass == Dns::ANY) && (question.type == type || question.type == Dns::ANY);
}

} // namespace

MdnsResponder::MdnsResponder(UdpMulticastSocket& socket, Clock& clock, Random& random, MdnsService service, uint16_t port,
    std::string group)
    : m_socket(socket)
    , m_clock(clock)
    , m_random(random)
    , m_service(std::move(service))
    , m_baseInstance(m_service.instance)
    , m_port(port)
    , m_group(std::move(group))
{
}

std::string MdnsResponder::serviceName() const
{
    return m_service.type + ".local";
}

std::string MdnsResponder::instanceName() const
{
    return m_service.instance + "." + serviceName();
}

std::string MdnsResponder::hostName() const
{
    return m_service.host + ".local";
}

Dns::Record MdnsResponder::record(Which which) const
{
    Dns::Record r;
    switch (which) {
    case ServicesPtr:
        r.name = kServicesName;
        r.type = Dns::PTR;
        r.ttl = kOtherTtl;
        r.target = serviceName();
        break;
    case Ptr:
        r.name = serviceName();
        r.type = Dns::PTR;
        r.ttl = kOtherTtl;
        r.target = instanceName();
        break;
    case Srv:
        r.name = instanceName();
        r.type = Dns::SRV;
        r.ttl = kHostTtl;
        r.cacheFlush = true;
        r.port = m_service.port;
        r.target = hostName();
        break;
    case Txt:
        r.name = instanceName();
        r.type = Dns::TXT;
        r.ttl = kOtherTtl;
        r.cacheFlush = true;
        r.text = m_service.txt;
        break;
    case A: {
        r.name = hostName();
        r.type = Dns::A;
        r.ttl = kHostTtl;
        r.cacheFlush = true;
        in_addr address { };
        inet_pton(AF_INET, m_service.address.c_str(), &address);
        auto* bytes = reinterpret_cast<const uint8_t*>(&address.s_addr);
        r.data.assign(bytes, bytes + 4);
        break;
    }
    case kRecordCount:
        break;
    }
    return r;
}

void MdnsResponder::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

void MdnsResponder::send(const Dns::Message& message, const Endpoint& to)
{
    auto bytes = Dns::write(message);
    if (!m_socket.sendTo(to, bytes.data(), bytes.size()))
        log("mdns: send to " + to.address + ":" + std::to_string(to.port) + " failed");
}

bool MdnsResponder::start()
{
    if (!m_socket.open(m_port)) {
        log("mdns: can't open port " + std::to_string(m_port));
        return false;
    }
    join();
    uint8_t jitter = 0;
    m_random.fill(&jitter, 1);
    m_phase = Phase::Probing;
    m_probesSent = 0;
    m_announcementsSent = 0;
    m_nextTimer = m_clock.monotonicMs() + jitter % kProbeGapMs;
    log("mdns: probing for \"" + m_service.instance + "\" and " + hostName() + " at " + m_service.address + ", port "
        + std::to_string(m_service.port));
    return true;
}

void MdnsResponder::sendProbe()
{
    Dns::Message probe;
    Dns::Question instance { instanceName(), Dns::ANY, Dns::kClassIn, m_probesSent == 0 };
    Dns::Question host { hostName(), Dns::ANY, Dns::kClassIn, m_probesSent == 0 };
    probe.questions = { instance, host };
    probe.authorities = { record(Srv), record(Txt), record(A) };
    for (auto& r : probe.authorities)
        r.cacheFlush = false;
    send(probe, { m_group, m_port });
}

void MdnsResponder::announce(uint32_t ttl)
{
    Dns::Message message;
    message.flags = Dns::kFlagResponse | Dns::kFlagAuthoritative;
    for (int which = 0; which < kRecordCount; ++which) {
        auto r = record(static_cast<Which>(which));
        if (!ttl)
            r.ttl = 0;
        message.answers.push_back(r);
        m_lastMulticast[which] = m_clock.monotonicMs();
    }
    send(message, { m_group, m_port });
    ++m_stats.announcements;
}

void MdnsResponder::stop()
{
    if (m_phase == Phase::Announced) {
        announce(0);
        log("mdns: goodbye sent");
    }
    m_phase = Phase::Stopped;
    m_socket.close();
}

void MdnsResponder::step(uint32_t waitMs)
{
    if (m_phase == Phase::Stopped)
        return;
    uint64_t now = m_clock.monotonicMs();
    uint32_t wait = waitMs;
    if (m_nextTimer > now && m_nextTimer - now < wait)
        wait = static_cast<uint32_t>(m_nextTimer - now);
    else if (m_nextTimer <= now)
        wait = 0;
    uint8_t buffer[kMaxPacket];
    Endpoint from;
    int got = m_socket.receive(buffer, sizeof(buffer), from, wait);
    if (got > 0)
        handlePacket(buffer, static_cast<size_t>(got), from);

    now = m_clock.monotonicMs();
    if (now < m_nextTimer)
        return;
    if (m_phase == Phase::Probing) {
        if (m_probesSent < 3) {
            sendProbe();
            ++m_probesSent;
            m_nextTimer = now + kProbeGapMs;
            return;
        }
        m_phase = Phase::Announced;
        log("mdns: claimed \"" + m_service.instance + "\", announcing");
    }
    announce(kOtherTtl);
    ++m_announcementsSent;
    uint64_t gap = kReannounceMs;
    if (m_announcementsSent < 2)
        gap = kAnnounceGapMs;
    else if (m_eager)
        gap = std::min<uint64_t>(kAnnounceGapMs << std::min(m_announcementsSent - 1, 6), kEagerReannounceMs);
    m_nextTimer = now + gap;
}

void MdnsResponder::setEager(bool eager)
{
    if (eager == m_eager)
        return;
    m_eager = eager;
    log(eager ? "mdns: announcing often, nothing is signed in" : "mdns: signed in, announcing every 100 s");
    // Going eager starts the doubling gaps over from the next announcement.
    if (eager && m_phase == Phase::Announced) {
        m_announcementsSent = 1;
        m_nextTimer = std::min(m_nextTimer, m_clock.monotonicMs() + kAnnounceGapMs);
    }
}

void MdnsResponder::join()
{
    bool own = m_joinOnAddress && !m_service.address.empty() && m_service.address != "0.0.0.0";
    if (own && m_socket.joinGroup(m_group, m_service.address)) {
        log("mdns: joined " + m_group + " on " + m_service.address + ", the console's own address");
        return;
    }
    if (own)
        log("mdns: can't join " + m_group + " on " + m_service.address + ", trying any interface");
    if (m_socket.joinGroup(m_group, ""))
        log("mdns: joined " + m_group + " on any interface (INADDR_ANY)");
    else
        log("mdns: can't join " + m_group + ", so only unicast queries reach this");
}

void MdnsResponder::setAddress(const std::string& address)
{
    if (address == m_service.address)
        return;
    log("mdns: the address changed to " + address + ", announcing again");
    m_service.address = address;
    if (m_joinOnAddress && m_phase != Phase::Stopped)
        join();
    m_lastMulticast[A] = 0;
    if (m_phase == Phase::Announced) {
        m_announcementsSent = 0;
        m_nextTimer = m_clock.monotonicMs();
    }
}

void MdnsResponder::handlePacket(const uint8_t* data, size_t size, const Endpoint& from)
{
    ++m_stats.datagrams;
    Dns::Message message;
    if (!Dns::parse(data, size, message)) {
        ++m_stats.malformed;
        return;
    }
    if (message.isResponse()) {
        ++m_stats.responses;
        handleResponse(message);
        return;
    }
    if (m_senders.size() < kLoggedSenders && std::find(m_senders.begin(), m_senders.end(), from.address) == m_senders.end()) {
        m_senders.push_back(from.address);
        bool ours = false;
        for (auto& question : message.questions)
            ours = ours || Dns::sameName(question.name, serviceName()) || Dns::sameName(question.name, instanceName())
                || Dns::sameName(question.name, hostName());
        log("mdns: first query from " + from.address + ", port " + std::to_string(from.port) + ", "
            + std::to_string(message.questions.size()) + " questions, " + (ours ? "one for this service" : "none for this service"));
    }
    handleQuery(message, from);
}

void MdnsResponder::rename()
{
    ++m_renames;
    ++m_stats.conflicts;
    m_service.instance = m_baseInstance + " (" + std::to_string(m_renames + 1) + ")";
    m_phase = Phase::Probing;
    m_probesSent = 0;
    m_announcementsSent = 0;
    m_nextTimer = m_clock.monotonicMs() + (m_renames > kFastRenames ? 5000 : kProbeGapMs);
    log("mdns: the name is taken, trying \"" + m_service.instance + "\"");
}

void MdnsResponder::handleResponse(const Dns::Message& message)
{
    if (m_phase == Phase::Stopped)
        return;
    const Which unique[] = { Srv, Txt, A };
    for (const auto* section : { &message.answers, &message.additionals }) {
        for (const auto& theirs : *section) {
            for (Which which : unique) {
                auto ours = record(which);
                if (theirs.type != ours.type || !Dns::sameName(theirs.name, ours.name) || theirs.sameData(ours) || !theirs.ttl)
                    continue;
                if (m_phase == Phase::Probing) {
                    rename();
                    return;
                }
                // Someone else claims a name we announced: probe again, which renames if they
                // answer the probe.
                log("mdns: another host answers for " + ours.name + ", probing again");
                ++m_stats.conflicts;
                m_phase = Phase::Probing;
                m_probesSent = 0;
                m_announcementsSent = 0;
                m_nextTimer = m_clock.monotonicMs() + kProbeGapMs;
                return;
            }
        }
    }
}

void MdnsResponder::handleQuery(const Dns::Message& message, const Endpoint& from)
{
    // Names that aren't ours yet get no answers.
    if (m_phase != Phase::Announced)
        return;
    ++m_stats.queries;
    bool legacy = from.port != m_port;
    bool unicast = legacy;
    bool probe = !message.authorities.empty();
    std::vector<Which> answers;
    std::vector<Which> additionals;
    std::string asked;
    auto add = [](std::vector<Which>& list, Which which) {
        for (Which w : list) {
            if (w == which)
                return;
        }
        list.push_back(which);
    };
    for (const auto& question : message.questions) {
        bool matched = false;
        if (Dns::sameName(question.name, kServicesName) && asks(question, Dns::PTR)) {
            add(answers, ServicesPtr);
            matched = true;
        }
        if (Dns::sameName(question.name, serviceName()) && asks(question, Dns::PTR)) {
            add(answers, Ptr);
            add(additionals, Srv);
            add(additionals, Txt);
            add(additionals, A);
            matched = true;
        }
        if (Dns::sameName(question.name, instanceName())) {
            if (asks(question, Dns::SRV)) {
                add(answers, Srv);
                add(additionals, A);
                matched = true;
            }
            if (asks(question, Dns::TXT)) {
                add(answers, Txt);
                matched = true;
            }
        }
        if (Dns::sameName(question.name, hostName()) && asks(question, Dns::A)) {
            add(answers, A);
            matched = true;
        }
        if (matched) {
            unicast = unicast || question.unicastResponse;
            asked += (asked.empty() ? "" : ", ") + std::string(typeName(question.type)) + " " + question.name;
        }
    }
    if (answers.empty())
        return;

    // Known answers: a record the asker already holds with half its TTL or more left.
    auto known = [&](Which which) {
        auto ours = record(which);
        for (const auto& theirs : message.answers) {
            if (Dns::sameName(theirs.name, ours.name) && theirs.sameData(ours) && theirs.ttl >= ours.ttl / 2)
                return true;
        }
        return false;
    };
    uint64_t now = m_clock.monotonicMs();
    auto keep = [&](std::vector<Which>& list, bool isAnswer) {
        std::vector<Which> kept;
        for (Which which : list) {
            if (known(which)) {
                ++m_stats.suppressed;
                continue;
            }
            if (!isAnswer) {
                bool inAnswers = false;
                for (Which w : answers)
                    inAnswers = inAnswers || w == which;
                if (inAnswers)
                    continue;
            }
            if (!unicast && !probe && m_lastMulticast[which] && now - m_lastMulticast[which] < kRateLimitMs) {
                ++m_stats.rateLimited;
                continue;
            }
            kept.push_back(which);
        }
        list = kept;
    };
    keep(answers, true);
    keep(additionals, false);
    if (answers.empty()) {
        log("mdns: query from " + from.address + ":" + std::to_string(from.port) + " for " + asked + ": already known or sent within 1 s");
        return;
    }

    Dns::Message response;
    response.flags = Dns::kFlagResponse | Dns::kFlagAuthoritative;
    if (legacy) {
        response.id = message.id;
        response.questions = message.questions;
        for (auto& question : response.questions)
            question.unicastResponse = false;
    }
    auto build = [&](const std::vector<Which>& list, std::vector<Dns::Record>& out) {
        for (Which which : list) {
            auto r = record(which);
            if (legacy) {
                r.cacheFlush = false;
                if (r.ttl > kLegacyTtl)
                    r.ttl = kLegacyTtl;
            }
            out.push_back(r);
            if (!unicast)
                m_lastMulticast[which] = now;
        }
    };
    build(answers, response.answers);
    build(additionals, response.additionals);
    send(response, unicast ? from : Endpoint { m_group, m_port });
    ++m_stats.answered;
    log("mdns: query from " + from.address + ":" + std::to_string(from.port) + " for " + asked + ": answered "
        + std::to_string(response.answers.size()) + " + " + std::to_string(response.additionals.size()) + " "
        + (legacy ? "unicast (legacy)" : unicast ? "unicast" : "multicast"));
}

} // namespace App
