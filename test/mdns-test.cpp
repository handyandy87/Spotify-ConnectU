// The DNS wire format and the mDNS responder on fake sockets and a fake clock: round trips,
// compression, malformed packets, probing, announcing, the answer rules, conflicts and goodbye. Then
// a fuzzer: random packets, every truncation and random changes to good ones, through the parser
// and the responder, which must never crash, hang or read outside the packet.

#include "Dns.h"
#include "MdnsResponder.h"
#include "check.h"
#include "fake/FakeClock.h"
#include "fake/FakeNet.h"
#include "fake/FakeRandom.h"

#include <chrono>
#include <cstdlib>

using namespace App;

namespace {

MdnsService service()
{
    return { "Nintendo Wii U", "_spotify-connect._tcp", "wiiu-e2bd47", "192.0.2.10", 4070, { "VERSION=1.0", "CPath=/zc", "Stack=SP" } };
}

bool logged(const std::vector<std::string>& lines, const std::string& part)
{
    for (auto& line : lines)
        if (line.find(part) != std::string::npos)
            return true;
    return false;
}

std::string bytes(const std::vector<uint8_t>& data)
{
    return { data.begin(), data.end() };
}

std::vector<uint8_t> query(const std::string& name, uint16_t type, bool unicast = false, uint16_t id = 0)
{
    Dns::Message message;
    message.id = id;
    message.questions.push_back({ name, type, Dns::kClassIn, unicast });
    return Dns::write(message);
}

bool parseSent(const FakeUdpSocket::Datagram& datagram, Dns::Message& message)
{
    return Dns::parse(reinterpret_cast<const uint8_t*>(datagram.data.data()), datagram.data.size(), message);
}

void testWireFormat()
{
    Dns::Message message;
    message.id = 0x1234;
    message.flags = Dns::kFlagResponse | Dns::kFlagAuthoritative;
    message.questions.push_back({ "_spotify-connect._tcp.local", Dns::PTR, Dns::kClassIn, true });
    Dns::Record ptr;
    ptr.name = "_spotify-connect._tcp.local";
    ptr.type = Dns::PTR;
    ptr.ttl = 4500;
    ptr.target = "Nintendo Wii U._spotify-connect._tcp.local";
    Dns::Record srv;
    srv.name = ptr.target;
    srv.type = Dns::SRV;
    srv.cacheFlush = true;
    srv.ttl = 120;
    srv.port = 4070;
    srv.target = "wiiu.local";
    Dns::Record txt;
    txt.name = ptr.target;
    txt.type = Dns::TXT;
    txt.text = { "VERSION=1.0", "CPath=/zc", "" };
    Dns::Record a;
    a.name = "wiiu.local";
    a.type = Dns::A;
    a.data = { 192, 0, 2, 10 };
    message.answers = { ptr };
    message.authorities = { srv };
    message.additionals = { txt, a };
    auto wire = Dns::write(message);
    Dns::Message back;
    check(Dns::parse(wire.data(), wire.size(), back), "a written message parses");
    check(back.id == 0x1234 && back.isResponse() && back.questions.size() == 1 && back.questions[0].unicastResponse
            && back.answers.size() == 1 && back.authorities.size() == 1 && back.additionals.size() == 2,
        "the sections come back");
    check(back.answers[0].target == ptr.target && back.authorities[0].sameData(srv) && back.authorities[0].cacheFlush
            && back.additionals[0].text == txt.text && back.additionals[1].sameData(a),
        "the records come back");

    int refused = 0;
    for (size_t size = 0; size < wire.size(); ++size) {
        Dns::Message cut;
        if (!Dns::parse(wire.data(), size, cut))
            ++refused;
    }
    check(refused == static_cast<int>(wire.size()), "every truncation is refused",
        std::to_string(refused) + " of " + std::to_string(wire.size()));

    // A response the way a resolver compresses it: the answer's name points at the question's.
    std::vector<uint8_t> compressed = { 0, 0, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0,
        4, 'w', 'i', 'i', 'u', 5, 'l', 'o', 'c', 'a', 'l', 0, 0, 1, 0, 1,
        0xc0, 12, 0, 12, 0, 1, 0, 0, 0, 10, 0, 6, 3, 'a', 'b', 'c', 0xc0, 17 };
    Dns::Message decoded;
    check(Dns::parse(compressed.data(), compressed.size(), decoded) && decoded.answers.size() == 1
            && decoded.answers[0].name == "wiiu.local" && decoded.answers[0].target == "abc.local",
        "compression pointers in names and in PTR data");

    auto bad = compressed;
    bad[29] = 28;
    check(!Dns::parse(bad.data(), bad.size(), decoded), "a pointer to itself is refused");
    bad = compressed;
    bad[29] = 40;
    check(!Dns::parse(bad.data(), bad.size(), decoded), "a pointer forward is refused");
    bad = compressed;
    bad[12] = 0x44;
    check(!Dns::parse(bad.data(), bad.size(), decoded), "an extended label type is refused");
    bad = compressed;
    bad[39] = 5;
    check(!Dns::parse(bad.data(), bad.size(), decoded), "PTR data shorter than its name is refused");

    std::string longName;
    for (int i = 0; i < 5; ++i)
        longName += std::string(60, 'x') + ".";
    longName += "local";
    auto tooLong = query(longName, Dns::A);
    check(!Dns::parse(tooLong.data(), tooLong.size(), decoded), "a name over 255 bytes is refused");
    std::vector<uint8_t> lies = { 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    check(!Dns::parse(lies.data(), lies.size(), decoded), "counts that can't fit are refused");
    check(Dns::sameName("Nintendo WII U._Spotify-Connect._tcp.LOCAL", "nintendo wii u._spotify-connect._tcp.local"),
        "names compare without case");
}

// Steps the responder through probing and the first announcement.
void bringUp(MdnsResponder& responder, FakeClock& clock)
{
    responder.start();
    for (int i = 0; i < 20 && !responder.announced(); ++i) {
        responder.step(0);
        clock.advance(250);
    }
}

void testResponder()
{
    FakeUdpSocket socket;
    FakeClock clock;
    FakeRandom random;
    MdnsResponder responder(socket, clock, random, service());
    std::vector<std::string> lines;
    responder.setLog([&](const std::string& line) { lines.push_back(line); });
    bringUp(responder, clock);
    check(socket.port() == 5353 && socket.groups().size() == 1 && socket.groups()[0] == "224.0.0.251", "binds 5353 and joins the group");
    check(responder.announced(), "claims the names after probing");
    int probes = 0;
    for (const auto& sent : socket.sent()) {
        Dns::Message m;
        if (parseSent(sent, m) && !m.isResponse() && m.authorities.size() == 3)
            ++probes;
    }
    check(probes == 3, "three probes with the records in the authority section", std::to_string(probes));
    Dns::Message announcement;
    check(parseSent(socket.sent().back(), announcement) && announcement.isResponse() && announcement.answers.size() == 5
            && socket.sent().back().peer.address == "224.0.0.251",
        "announces the five records to the group");
    bool txtRight = false;
    for (const auto& r : announcement.answers)
        txtRight = txtRight || (r.type == Dns::TXT && r.text.size() == 3 && r.text[1] == "CPath=/zc");
    check(txtRight, "the TXT record carries CPath");
    clock.advance(1000);
    size_t before = socket.sent().size();
    responder.step(0);
    check(socket.sent().size() == before + 1, "a second announcement a second later");

    // A phone browsing.
    clock.advance(2000);
    before = socket.sent().size();
    Endpoint phone { "192.0.2.50", 5353 };
    socket.deliver(phone, bytes(query("_spotify-connect._tcp.local", Dns::PTR)));
    responder.step(0);
    Dns::Message answer;
    check(socket.sent().size() == before + 1 && parseSent(socket.sent().back(), answer) && answer.answers.size() == 1
            && answer.answers[0].type == Dns::PTR && answer.additionals.size() == 3 && socket.sent().back().peer.address == "224.0.0.251",
        "a PTR query gets the PTR and SRV, TXT and A beside it, multicast");
    socket.deliver(phone, bytes(query("_spotify-connect._tcp.local", Dns::PTR)));
    responder.step(0);
    check(socket.sent().size() == before + 1 && responder.stats().rateLimited > 0, "the same query within a second gets nothing");
    clock.advance(1000);
    Dns::Message knowing;
    knowing.questions.push_back({ "_spotify-connect._tcp.local", Dns::PTR, Dns::kClassIn, false });
    knowing.answers.push_back(answer.answers[0]);
    socket.deliver(phone, bytes(Dns::write(knowing)));
    responder.step(0);
    check(socket.sent().size() == before + 1 && responder.stats().suppressed > 0, "a known answer isn't sent again");
    knowing.answers[0].ttl = 100;
    socket.deliver(phone, bytes(Dns::write(knowing)));
    responder.step(0);
    check(socket.sent().size() == before + 2, "a known answer under half its TTL is sent again");

    socket.deliver(phone, bytes(query("_spotify-connect._tcp.local", Dns::PTR, true)));
    responder.step(0);
    check(socket.sent().back().peer.address == "192.0.2.50" && socket.sent().back().peer.port == 5353, "a QU question gets a unicast answer");

    Endpoint resolver { "192.0.2.51", 41000 };
    socket.deliver(resolver, bytes(query("Nintendo Wii U._spotify-connect._tcp.local", Dns::SRV, false, 0xbeef)));
    responder.step(0);
    Dns::Message legacy;
    check(parseSent(socket.sent().back(), legacy) && socket.sent().back().peer.port == 41000 && legacy.id == 0xbeef
            && legacy.questions.size() == 1 && legacy.answers.size() == 1 && legacy.answers[0].ttl == 10 && legacy.answers[0].port == 4070
            && legacy.additionals.size() == 1,
        "a resolver not on 5353 gets a unicast answer with its id, the question and a 10 s TTL");

    before = socket.sent().size();
    socket.deliver(phone, bytes(query("_googlecast._tcp.local", Dns::PTR)));
    socket.deliver(phone, bytes(query("wiiu-e2bd47.local", Dns::AAAA)));
    responder.step(0);
    responder.step(0);
    check(socket.sent().size() == before, "questions about other names or types get nothing");
    clock.advance(1000);
    socket.deliver(phone, bytes(query("WIIU-E2BD47.local", Dns::A)));
    responder.step(0);
    Dns::Message aAnswer;
    check(socket.sent().size() == before + 1 && parseSent(socket.sent().back(), aAnswer) && aAnswer.answers.size() == 1
            && aAnswer.answers[0].data == std::vector<uint8_t>({ 192, 0, 2, 10 }),
        "the A record, asked in capitals");
    socket.deliver(phone, bytes(query("_services._dns-sd._udp.local", Dns::PTR)));
    responder.step(0);
    Dns::Message types;
    check(parseSent(socket.sent().back(), types) && types.answers.size() == 1 && types.answers[0].target == "_spotify-connect._tcp.local",
        "the service type list");

    clock.advance(MdnsResponder::kReannounceMs);
    before = socket.sent().size();
    responder.step(0);
    check(socket.sent().size() == before + 1, "announces again on the schedule");

    responder.stop();
    Dns::Message goodbye;
    bool zero = parseSent(socket.sent().back(), goodbye) && goodbye.answers.size() == 5;
    for (const auto& r : goodbye.answers)
        zero = zero && r.ttl == 0;
    check(zero && !socket.isOpen(), "goodbye with TTL 0 on stop, and the socket closed");
}

void testEager()
{
    FakeUdpSocket socket;
    FakeClock clock;
    FakeRandom random;
    MdnsResponder responder(socket, clock, random, service());
    std::vector<std::string> lines;
    responder.setLog([&](const std::string& line) { lines.push_back(line); });
    responder.setEager(true);
    bringUp(responder, clock);
    uint64_t claimed = clock.monotonicMs();
    // Announcements at 0 and 1 s, then gaps doubling from 2 s up to 30 s.
    std::vector<uint64_t> times;
    unsigned seen = responder.stats().announcements;
    while (clock.monotonicMs() - claimed < 130000) {
        clock.advance(100);
        responder.step(0);
        if (responder.stats().announcements != seen) {
            seen = responder.stats().announcements;
            times.push_back((clock.monotonicMs() - claimed + 50) / 1000);
        }
    }
    std::string list;
    for (auto t : times)
        list += std::to_string(t) + " ";
    // bringUp ends with the second announcement, a second after the first.
    check(list.rfind("0 2 6 14 30 60 90 120 ", 0) == 0, "eager: gaps of 2, 4, 8 and 16 s after the first two, then every 30 s", list);

    responder.setEager(false);
    clock.advance(30000);
    responder.step(0);
    size_t before = responder.stats().announcements;
    clock.advance(60000);
    responder.step(0);
    check(responder.stats().announcements == before, "signed in: back to every 100 s");

    // A link change: the new address is announced at once.
    responder.setAddress("192.0.2.77");
    responder.step(0);
    Dns::Message announcement;
    bool hasNew = parseSent(socket.sent().back(), announcement);
    bool found = false;
    for (const auto& r : announcement.answers)
        found = found || (r.type == Dns::A && r.data == std::vector<uint8_t>({ 192, 0, 2, 77 }));
    check(hasNew && found && responder.stats().announcements == before + 1, "a new address is announced at once");

    // Every datagram is counted, and a sender's first query gets a line.
    unsigned datagrams = responder.stats().datagrams;
    Endpoint phone { "192.0.2.50", 5353 };
    socket.deliver(phone, bytes(query("_spotify-connect._tcp.local", Dns::PTR)));
    responder.step(0);
    clock.advance(1000);
    socket.deliver(phone, bytes(query("_spotify-connect._tcp.local", Dns::PTR)));
    responder.step(0);
    int firsts = 0;
    for (auto& line : lines)
        firsts += line.find("first query from 192.0.2.50, port 5353, 1 questions, one for this service") != std::string::npos;
    check(responder.stats().datagrams == datagrams + 2 && firsts == 1, "datagrams counted, one line for the sender's first query");
}

void testConflict()
{
    FakeUdpSocket socket;
    FakeClock clock;
    FakeRandom random;
    MdnsResponder responder(socket, clock, random, service());
    responder.start();
    responder.step(0);
    clock.advance(300);
    // Another device answers for the name with its own port.
    Dns::Message theirs;
    theirs.flags = Dns::kFlagResponse | Dns::kFlagAuthoritative;
    Dns::Record srv;
    srv.name = "Nintendo Wii U._spotify-connect._tcp.local";
    srv.type = Dns::SRV;
    srv.ttl = 120;
    srv.port = 9999;
    srv.target = "other.local";
    theirs.answers.push_back(srv);
    socket.deliver({ "192.0.2.77", 5353 }, bytes(Dns::write(theirs)));
    responder.step(0);
    check(responder.instance() == "Nintendo Wii U (2)" && !responder.announced(), "a taken name while probing becomes \"Name (2)\"");
    for (int i = 0; i < 20 && !responder.announced(); ++i) {
        responder.step(0);
        clock.advance(250);
    }
    check(responder.announced(), "and the new name gets claimed");
    // Our own announcement coming back over the loop isn't a conflict.
    Dns::Message mine;
    parseSent(socket.sent().back(), mine);
    socket.deliver({ "192.0.2.10", 5353 }, socket.sent().back().data);
    responder.step(0);
    check(responder.announced() && responder.stats().conflicts == 1, "its own announcement isn't a conflict");
    // A query during probing is left alone.
    FakeUdpSocket quiet;
    MdnsResponder early(quiet, clock, random, service());
    early.start();
    quiet.deliver({ "192.0.2.50", 5353 }, bytes(query("_spotify-connect._tcp.local", Dns::PTR)));
    size_t before = quiet.sent().size();
    early.handlePacket(reinterpret_cast<const uint8_t*>(""), 0, { "192.0.2.50", 5353 });
    auto q = query("_spotify-connect._tcp.local", Dns::PTR);
    early.handlePacket(q.data(), q.size(), { "192.0.2.50", 5353 });
    check(quiet.sent().size() == before, "no answers before the names are claimed");
}

uint32_t nextRandom(uint64_t& state)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return static_cast<uint32_t>(state);
}

void fuzz()
{
    FakeUdpSocket socket;
    FakeClock clock;
    FakeRandom random;
    MdnsResponder responder(socket, clock, random, service());
    bringUp(responder, clock);

    std::vector<std::vector<uint8_t>> seeds;
    seeds.push_back(query("_spotify-connect._tcp.local", Dns::PTR));
    seeds.push_back(query("Nintendo Wii U._spotify-connect._tcp.local", Dns::ANY, true));
    for (const auto& sent : socket.sent())
        seeds.emplace_back(sent.data.begin(), sent.data.end());
    seeds.push_back({ 0, 0, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0, 4, 'w', 'i', 'i', 'u', 5, 'l', 'o', 'c', 'a', 'l', 0, 0, 1, 0, 1,
        0xc0, 12, 0, 12, 0, 1, 0, 0, 0, 10, 0, 6, 3, 'a', 'b', 'c', 0xc0, 17 });

    const char* envRounds = getenv("FUZZ_ROUNDS");
    long rounds = envRounds ? atol(envRounds) : 200000;
    uint64_t state = 0x2545f4914f6cdd1dull;
    long parsed = 0;
    auto start = std::chrono::steady_clock::now();
    for (long i = 0; i < rounds; ++i) {
        std::vector<uint8_t> packet;
        uint32_t kind = nextRandom(state) % 4;
        if (kind == 0) {
            packet.resize(nextRandom(state) % 600);
            for (auto& b : packet)
                b = static_cast<uint8_t>(nextRandom(state));
            // Plausible counts make the parser go deeper.
            if (packet.size() >= 12) {
                for (int c = 4; c < 12; c += 2) {
                    packet[c] = 0;
                    packet[c + 1] = static_cast<uint8_t>(nextRandom(state) % 6);
                }
            }
        } else {
            packet = seeds[nextRandom(state) % seeds.size()];
            if (kind == 1) {
                packet.resize(nextRandom(state) % (packet.size() + 1));
            } else {
                int changes = 1 + nextRandom(state) % 8;
                for (int c = 0; c < changes && !packet.empty(); ++c) {
                    size_t at = nextRandom(state) % packet.size();
                    uint32_t how = nextRandom(state) % 3;
                    if (how == 0)
                        packet[at] = static_cast<uint8_t>(nextRandom(state));
                    else if (how == 1)
                        packet[at] = 0xc0 | (nextRandom(state) & 0x3f);
                    else
                        packet[at] = static_cast<uint8_t>(nextRandom(state) % 64);
                }
            }
        }
        Dns::Message message;
        // An exact-size copy, so a sanitizer sees a read past the end.
        auto* exact = new uint8_t[packet.size() ? packet.size() : 1];
        std::copy(packet.begin(), packet.end(), exact);
        if (Dns::parse(exact, packet.size(), message))
            ++parsed;
        responder.handlePacket(exact, packet.size(), { "192.0.2.99", static_cast<uint16_t>(kind == 3 ? 40000 : 5353) });
        delete[] exact;
        if (i % 1000 == 0)
            clock.advance(700);
    }
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    check(true, "fuzzed the parser and the responder",
        std::to_string(rounds) + " packets, " + std::to_string(parsed) + " parsed, " + std::to_string(responder.stats().malformed)
            + " malformed, " + std::to_string(static_cast<int>(seconds * 1000)) + " ms");
}

} // namespace

// The group joined on the service's own address, INADDR_ANY when that fails, and again on a new
// address after a link change. Off, it joins on INADDR_ANY as before.
void testJoinOnAddress()
{
    {
        FakeUdpSocket socket;
        FakeClock clock;
        FakeRandom random;
        MdnsResponder responder(socket, clock, random, service());
        std::vector<std::string> lines;
        responder.setLog([&](const std::string& line) { lines.push_back(line); });
        responder.setJoinOnAddress(true);
        responder.start();
        check(socket.interfaces() == std::vector<std::string> { "192.0.2.10" } && logged(lines, "joined 224.0.0.251 on 192.0.2.10, the console's own address"),
            "join on address: joins on the console's own address and says so");
        responder.setAddress("192.0.2.11");
        check(socket.interfaces().size() == 2 && socket.interfaces()[1] == "192.0.2.11", "join on address: joins again after the address changes");
    }
    {
        FakeUdpSocket socket;
        FakeClock clock;
        FakeRandom random;
        socket.refuseInterface = "192.0.2.10";
        MdnsResponder responder(socket, clock, random, service());
        std::vector<std::string> lines;
        responder.setLog([&](const std::string& line) { lines.push_back(line); });
        responder.setJoinOnAddress(true);
        responder.start();
        check(socket.interfaces() == std::vector<std::string> { "" } && logged(lines, "can't join 224.0.0.251 on 192.0.2.10, trying any interface")
                && logged(lines, "joined 224.0.0.251 on any interface (INADDR_ANY)"),
            "join on address: falls back to any interface when that join fails");
    }
    {
        FakeUdpSocket socket;
        FakeClock clock;
        FakeRandom random;
        MdnsResponder responder(socket, clock, random, service());
        responder.start();
        responder.setAddress("192.0.2.11");
        check(socket.interfaces() == std::vector<std::string> { "" }, "join on address: off, one join on any interface");
    }
}

int main()
{
    testWireFormat();
    testResponder();
    testEager();
    testConflict();
    testJoinOnAddress();
    fuzz();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
