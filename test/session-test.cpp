// The session against the fake access point in FakeAp.h, over fake sockets and the fake clock: a
// welcome, pings, refusals, hangs and garbage, reconnects and backoff. Then the driver end to end:
// a pairing blob signs in and leaves credentials.bin, a restart signs in from the file, forget goes
// back to pairing, and nothing in the logs is a credential or a user name.

#include "ApSession.h"
#include "ClientId.h"
#include "CredentialStore.h"
#include "DeviceCode.h"
#include "FakeAp.h"
#include "FakeDealer.h"
#include "FakePlayer.h"
#include "Config.h"
#include "SessionDriver.h"
#include "ZeroconfHandler.h"
#include "check.h"
#include "fake/FakeClock.h"
#include "fake/FakeExecutor.h"
#include "fake/FakeHttpClient.h"
#include "fake/FakeNet.h"
#include "fake/FakeRandom.h"
#include "fake/FakeStorage.h"
#include "vectors.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>

using namespace App;

namespace {

std::map<std::string, VectorSection> apVectors;
std::map<std::string, VectorSection> zeroconfVectors;

// Every log line from every test, checked for secrets at the end.
std::vector<std::string> allLines;

bool logged(const std::vector<std::string>& lines, const std::string& part)
{
    for (auto& line : lines)
        if (line.find(part) != std::string::npos)
            return true;
    return false;
}

struct Rig {
    FakeClock clock;
    FakeRandom random;
    FakeHttpClient http;
    FakeAp ap { clock, apVectors["rsa"] };
    bool refuseConnect { false };
    FakeTcpConnector connector { [this](const std::string&, uint16_t) -> std::unique_ptr<TcpStream> {
        if (refuseConnect)
            return nullptr;
        return ap.connect();
    } };
    std::vector<std::string> lines;
    std::vector<ApSession::Status> statuses;
    std::vector<LoginMaterial> stored;
    std::vector<uint8_t> packets;

    Rig() { http.answer(kApResolveUrl, 200, "{\"accesspoint\":[\"ap.example:80\",\"ap.example:443\"]}"); }

    ApSession::Options options()
    {
        ApSession::Options o;
        o.deviceId = "0123456789abcdef0123456789abcdef01234567";
        o.serverModulus = ap.modulus();
        return o;
    }
    ApSession::Callbacks callbacks(bool takePackets = false)
    {
        ApSession::Callbacks c;
        c.status = [this](ApSession::Status s) { statuses.push_back(s); };
        c.credential = [this](const LoginMaterial& login) {
            LoginMaterial copy;
            copy.userName = login.userName;
            copy.authType = login.authType;
            copy.authData = login.authData;
            stored.push_back(std::move(copy));
        };
        if (takePackets)
            c.packet = [this](uint8_t cmd, const std::vector<uint8_t>&) { packets.push_back(cmd); };
        c.log = [this](const std::string& line) {
            lines.push_back(line);
            allLines.push_back(line);
        };
        return c;
    }
};

LoginMaterial testLogin()
{
    LoginMaterial login;
    login.userName = "testuser";
    login.authType = 1;
    login.authData = std::vector<uint8_t>(48, 0xa7);
    return login;
}

void steps(ApSession& session, int count, uint32_t waitMs = 50)
{
    for (int i = 0; i < count; ++i)
        session.step(waitMs);
}

void testWelcome(size_t chunk)
{
    std::string name = chunk == 1 ? "one-byte reads: " : "welcome: ";
    Rig rig;
    rig.ap.readChunk = chunk;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    check(login.authData.empty() && login.userName.empty(), (name + "signIn takes the login").c_str());
    check(session.status() == ApSession::Status::Connecting, (name + "connecting").c_str());
    session.step(50);
    check(session.status() == ApSession::Status::Ready, (name + "ready after one step").c_str());
    check(rig.connector.attempts().size() == 1 && rig.connector.attempts()[0].port == 443
            && rig.connector.attempts()[0].receiveBuffer == kApReceiveBuffer && rig.connector.attempts()[0].timeoutMs == kConnectTimeoutMs,
        (name + "connects to 443 first with a 128 KiB window").c_str());
    check(rig.ap.platform == kPlatformLinuxX8664 && rig.ap.version == kClientVersion, (name + "hello carries the client id").c_str());
    check(rig.ap.logins.size() == 1, (name + "one login").c_str());
    if (rig.ap.logins.size() == 1) {
        auto& sent = rig.ap.logins[0];
        check(sent.userName == "testuser" && sent.authType == 1 && sent.authData == testLogin().authData, (name + "login carries the blob's credential").c_str());
        check(sent.deviceId == rig.options().deviceId && sent.versionString == clientVersionString() && sent.cpu == kCpuUnknown
                && sent.os == kOsUnknown,
            (name + "login carries the device id and version").c_str());
    }
    check(rig.stored.size() == 1 && rig.stored[0].userName == "canonical-user" && rig.stored[0].authType == 1
            && rig.stored[0].authData == rig.ap.reusable,
        (name + "the reusable credential goes to the store callback").c_str());
    check(session.userName() == "canonical-user", (name + "user name kept").c_str());
    steps(session, chunk == 1 ? 400 : 3);
    check(session.country() == "SE", (name + "country kept").c_str());
    check(session.productType() == "premium" && !session.productInfo().empty(), (name + "product info kept").c_str());
    check(rig.ap.pongs.size() == 1 && rig.ap.pongs[0] == std::vector<uint8_t>({ 0, 0, 0, 1 }), (name + "ping answered with the same bytes").c_str());
    check(logged(rig.lines, "ap: packet 0x76 dropped, 2 bytes"), (name + "other packets dropped with their length").c_str());
}

void testShortSession()
{
    Rig rig;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    steps(session, 3);
    check(session.status() == ApSession::Status::Ready, "short session: signed in");
    rig.ap.closeConnection();
    session.step(10);
    check(session.status() == ApSession::Status::Waiting && session.retryAt() == rig.clock.monotonicMs() + kFirstBackoffMs,
        "short session: a close right after the welcome waits before signing in");
    check(logged(rig.lines, "that was a short session, waiting 1000 ms"), "short session: the wait is logged");
    rig.clock.advance(kFirstBackoffMs);
    steps(session, 3);
    check(session.status() == ApSession::Status::Ready && rig.ap.connections == 2, "short session: signed in after the wait");
    rig.ap.closeConnection();
    session.step(10);
    check(session.status() == ApSession::Status::Waiting && session.retryAt() == rig.clock.monotonicMs() + 2 * kFirstBackoffMs,
        "short session: the second short one waits twice as long");
    rig.clock.advance(2 * kFirstBackoffMs);
    steps(session, 3);
    rig.clock.advance(kShortSessionMs);
    rig.ap.closeConnection();
    session.step(10);
    check(session.status() == ApSession::Status::Connecting, "short session: a long one signs in at once");
}

void testKeepalive()
{
    Rig rig;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    steps(session, 3);
    // Pings every 60 s keep it up.
    for (int minute = 0; minute < 5; ++minute) {
        steps(session, 60, 1000);
        rig.ap.ping(100 + minute);
        session.step(10);
    }
    check(session.status() == ApSession::Status::Ready && rig.ap.connections == 1 && rig.ap.pongs.size() == 6,
        "keepalive: pings every minute keep one connection up");

    check(logged(rig.lines, "ap: first ping ") && logged(rig.lines, "after the welcome, 4 bytes, answered"), "keepalive: the first ping is logged");

    // Other packets count as life too: no ping for 3 minutes, but a packet every 100 s.
    for (int i = 0; i < 2; ++i) {
        steps(session, 100, 1000);
        rig.ap.send(0x1f, { 0 });
        session.step(10);
    }
    check(session.status() == ApSession::Status::Ready && rig.ap.connections == 1 && !logged(rig.lines, "connection lost"),
        "keepalive: any packet keeps the connection");

    // Then nothing for 125 s.
    steps(session, 124, 1000);
    check(!logged(rig.lines, "connection lost"), "keepalive: 124 s of silence is still up");
    steps(session, 2, 1000);
    check(logged(rig.lines, "nothing from the server in 125 s"), "keepalive: 125 s of silence is a lost connection");
    std::string lasted;
    for (auto& line : rig.lines)
        if (line.find("that connection lasted") != std::string::npos)
            lasted = line;
    check(lasted.find(" 6 pings, got ") != std::string::npos && lasted.find("0x04 x6") != std::string::npos
            && lasted.find("0x1f x2") != std::string::npos,
        "keepalive: the lost line says what the connection got", lasted);
    session.step(10);
    check(session.status() == ApSession::Status::Ready && rig.ap.connections == 2, "keepalive: signed in again on a new connection");
    check(rig.ap.logins.size() == 2 && rig.ap.logins[1].authData == rig.ap.reusable && rig.ap.logins[1].userName == "canonical-user",
        "keepalive: the reconnect uses the reusable credential");

    rig.ap.ackPongs = false;
    rig.ap.ping(7);
    session.step(10);
    steps(session, 21, 1000);
    check(logged(rig.lines, "no pong ack from the server"), "keepalive: no pong ack in 20 s is a lost connection");
}

void testTyped()
{
    Rig rig;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks(true));
    check(!session.send(0x4f, { 1 }), "send: refused before sign-in");
    LoginMaterial login = testLogin();
    session.signIn(login);
    steps(session, 3);
    check(session.send(PacketType::Pong, { 9, 9, 9, 9 }) && rig.ap.pongs.size() == 2 && rig.ap.pongs[1] == std::vector<uint8_t>({ 9, 9, 9, 9 }),
        "send: a typed packet reaches the server");
    rig.ap.send(0xb2, std::vector<uint8_t>(10, 1));
    session.step(10);
    check(!rig.packets.empty() && rig.packets.back() == 0xb2, "receive: packets go to the packet callback");
    check(std::count(rig.packets.begin(), rig.packets.end(), PacketType::CountryCode) == 1, "receive: the callback sees country too");
    session.close();
    check(session.status() == ApSession::Status::Idle && session.userName().empty(), "close: idle and the login wiped");
    check(!session.send(0x4f, { 1 }), "send: refused after close");
}

void testRefusals()
{
    struct Case {
        const char* name;
        FakeAp::Mode mode;
        uint32_t code;
        uint32_t expected;
    };
    Case cases[] = {
        { "login failed: bad credentials", FakeAp::Mode::Normal, ApError::BadCredentials, ApError::BadCredentials },
        { "login failed: premium required", FakeAp::Mode::Normal, ApError::PremiumAccountRequired, ApError::PremiumAccountRequired },
        { "refused at the hello: travel restriction", FakeAp::Mode::RefuseAtHello, ApError::TravelRestriction, ApError::TravelRestriction },
        { "refused in plaintext after the challenge", FakeAp::Mode::RefuseChallenge, 0, ApError::BadCredentials },
        { "upgrade", FakeAp::Mode::Upgrade, 0, kUpgradeRequired },
    };
    for (auto& c : cases) {
        Rig rig;
        rig.ap.mode = c.mode;
        rig.ap.failCode = c.code;
        ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
        LoginMaterial login = testLogin();
        session.signIn(login);
        session.step(50);
        check(session.status() == ApSession::Status::Failed && session.refusal() == c.expected && rig.ap.connections == 1 && rig.stored.empty(),
            c.name, "refusal " + std::to_string(session.refusal()));
        steps(session, 3);
        check(rig.ap.connections == 1, (std::string(c.name) + ", no retry").c_str());
    }

    // TryAnotherAP moves to the next address and keeps going.
    Rig rig;
    rig.ap.failCode = ApError::TryAnotherAp;
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    session.step(50);
    check(session.status() == ApSession::Status::Connecting && session.attempts() == 1, "login failed: try another AP keeps connecting");
    session.step(50);
    check(rig.connector.attempts().size() == 2 && rig.connector.attempts()[1].port == 80, "login failed: the next address is tried");

    // A retry delay on the refusal holds the next attempt that long, and the round goes on after it.
    Rig delayed;
    delayed.ap.failCode = ApError::TryAnotherAp;
    delayed.ap.failDelay = 5;
    ApSession held(delayed.connector, delayed.http, delayed.clock, delayed.random, delayed.options(), delayed.callbacks());
    LoginMaterial heldLogin = testLogin();
    held.signIn(heldLogin);
    held.step(50);
    check(held.status() == ApSession::Status::Waiting && held.retryAt() - delayed.clock.monotonicMs() == 5000
            && logged(delayed.lines, "waiting 5000 ms before the next attempt, the server's retry delay"),
        "login failed: the server's retry delay is the next wait");
    delayed.clock.advance(4900);
    steps(held, 2);
    check(delayed.connector.attempts().size() == 1, "login failed: no attempt before the delay is over");
    delayed.clock.advance(100);
    held.step(50);
    check(delayed.connector.attempts().size() == 2 && held.attempts() == 2, "login failed: then the next address, in the same round",
        std::to_string(held.attempts()));
}

void testFailures()
{
    struct Case {
        const char* name;
        FakeAp::Mode mode;
        const char* line;
        uint64_t perAttemptMs;
    };
    Case cases[] = {
        { "hang after the hello", FakeAp::Mode::HangAfterHello, "ap: no answer to the hello", kHandshakeTimeoutMs },
        { "hang after the login", FakeAp::Mode::HangAfterLogin, "no answer to the login", kLoginTimeoutMs },
        { "garbage after the login", FakeAp::Mode::GarbageAfterLogin, "bad MAC", 0 },
        { "bad signature", FakeAp::Mode::BadSignature, "isn't signed by the service's key", 0 },
    };
    for (auto& c : cases) {
        Rig rig;
        rig.ap.mode = c.mode;
        rig.ap.accepted.push_back(testLogin().authData);
        rig.ap.accepted.push_back(rig.ap.reusable);
        ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
        LoginMaterial login = testLogin();
        session.signIn(login);
        uint64_t before = rig.clock.monotonicMs();
        session.step(50);
        uint64_t took = rig.clock.monotonicMs() - before;
        check(session.status() == ApSession::Status::Connecting && logged(rig.lines, c.line), c.name);
        check(took >= c.perAttemptMs && took <= c.perAttemptMs + 1000, (std::string(c.name) + ", gives up in time").c_str(),
            std::to_string(took) + " ms");
        steps(session, kAttemptsPerRound - 1);
        check(session.status() == ApSession::Status::Waiting && rig.ap.connections == kAttemptsPerRound,
            (std::string(c.name) + ", waits after a round").c_str());
        check(rig.stored.empty(), (std::string(c.name) + ", nothing stored").c_str());
    }

    // Backoff doubles up to its cap and a working server ends it.
    Rig rig;
    rig.refuseConnect = true;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, rig.options(), rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    std::vector<uint64_t> waits;
    for (int round = 0; round < 9; ++round) {
        steps(session, kAttemptsPerRound);
        waits.push_back(session.retryAt() - rig.clock.monotonicMs());
        session.step(50);
        check(session.status() == ApSession::Status::Waiting || round == 0, "backoff: no attempt before the retry time");
        rig.clock.advance(session.retryAt() - rig.clock.monotonicMs());
    }
    check(waits[0] == 1000 && waits[1] == 2000 && waits[2] == 4000 && waits[6] == 60000 && waits[8] == 60000, "backoff: 1 s doubling to 60 s");
    check(logged(rig.lines, "ap: couldn't connect"), "backoff: connect failures logged");
    check(rig.connector.attempts()[0].port == 443 && rig.connector.attempts()[1].port == 80 && rig.connector.attempts()[2].port == 443,
        "backoff: addresses tried in turn");
    rig.refuseConnect = false;
    steps(session, 2);
    check(session.status() == ApSession::Status::Ready, "backoff: signed in once the server answers");

    // Garbage, then a close, while signed in.
    // More than the largest packet, so the MAC check comes whatever length the header decrypts to.
    rig.clock.advance(kShortSessionMs);
    rig.ap.garbage(70000);
    for (int i = 0; i < 40 && session.status() == ApSession::Status::Ready; ++i)
        session.step(10);
    check(logged(rig.lines, "a packet with a bad MAC") && session.status() == ApSession::Status::Connecting, "garbage packet: lost and signing in again");
    session.step(10);
    rig.clock.advance(kShortSessionMs);
    rig.ap.closeConnection();
    session.step(10);
    check(logged(rig.lines, "the server closed it"), "server close: lost and signing in again");
    session.step(10);
    check(session.status() == ApSession::Status::Ready, "server close: back up");
}

void testApresolveFallback()
{
    Rig rig;
    FakeHttpClient down;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    ApSession session(rig.connector, down, rig.clock, rig.random, rig.options(), rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    session.step(50);
    check(session.status() == ApSession::Status::Ready && rig.connector.attempts()[0].host == "ap.spotify.com"
            && rig.connector.attempts()[0].port == 443 && !session.resolver().fromService(),
        "apresolve down: the fallback address signs in");
}

// The driver, from a pairing blob to a stored credential to a restart.

// Storage whose settings.txt write waits while stall is set, as a slow card would.
class StallStorage : public FakeStorage {
public:
    std::atomic<bool> stall { false };
    std::atomic<bool> inside { false };

    bool write(const std::string& path, const std::string& data) override
    {
        while (path == "settings.txt" && stall) {
            inside = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return FakeStorage::write(path, data);
    }
};

struct DriverRig {
    FakeClock clock;
    FakeRandom random;
    FakeHttpClient http;
    FakeUdpSocket udp;
    FakeTcpListener listener;
    FakeStorage& storage;
    FakeAp ap { clock, apVectors["rsa"] };
    bool refuseConnect { false };
    FakeTcpConnector connector { [this](const std::string&, uint16_t) -> std::unique_ptr<TcpStream> {
        if (refuseConnect)
            return nullptr;
        return ap.connect();
    } };
    std::vector<std::string> lines;
    FakeExecutor executor;
    std::unique_ptr<SessionDriver> driver;

    DriverRig(FakeStorage& kept, bool persist = true, bool pairCode = true, bool keepSettings = false, bool offThread = false)
        : storage(kept)
    {
        http.answer(kApResolveUrl, 200, "{\"accesspoint\":[\"ap.example:443\"]}");
        auto& v = zeroconfVectors["pair"];
        if (!storage.exists(kDeviceIdFile))
            storage.write(kDeviceIdFile, v["device_id"] + "\n");
        SessionDriver::Options options;
        options.persist = persist;
        options.pairCode = pairCode;
        options.keepSettings = keepSettings;
        options.pairing.deviceName = "Nintendo Wii U";
        options.pairing.address = "192.0.2.10";
        options.pairing.privateKey = fromHex(v["device_private"]);
        options.session.serverModulus = ap.modulus();
        options.offThreadWaitMs = 100;
        SessionDriver::Parts parts { udp, listener, connector, http, clock, random, storage };
        if (offThread)
            parts.executor = &executor;
        driver = std::make_unique<SessionDriver>(parts, options,
            [this](const std::string& line) {
                if (getenv("SESSION_TEST_LOG"))
                    fprintf(stderr, "     %s\n", line.c_str());
                lines.push_back(line);
                allLines.push_back(line);
            });
    }

    void steps(int count)
    {
        for (int i = 0; i < count; ++i)
            driver->stepNetwork(50);
    }

    // The phone's addUser post, on a fake connection.
    void pair()
    {
        auto& v = zeroconfVectors["pair"];
        auto escape = [](const std::string& text) {
            static const char digits[] = "0123456789ABCDEF";
            std::string out;
            for (unsigned char c : text) {
                if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~')
                    out += static_cast<char>(c);
                else {
                    out += '%';
                    out += digits[c >> 4];
                    out += digits[c & 15];
                }
            }
            return out;
        };
        std::string form = "action=addUser&userName=" + escape(v["user"]) + "&blob=" + escape(v["blob_b64"]) + "&clientKey="
            + escape(v["client_key_b64"]) + "&deviceName=Test%20Phone";
        auto stream = std::make_unique<FakeTcpStream>();
        stream->feed("POST /zc HTTP/1.1\r\nHost: 192.0.2.10\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: "
            + std::to_string(form.size()) + "\r\n\r\n" + form);
        listener.connect(std::move(stream));
    }

    // Steps until a start with a stored credential signs in, which waits for mDNS to claim its name.
    void untilStoredSignIn()
    {
        for (int i = 0; i < 60 && !logged(lines, "signing in from the stored credential"); ++i) {
            clock.advance(100);
            driver->stepNetwork(50);
        }
    }

    bool hasEvent(const char* type)
    {
        for (auto& event : driver->takeEvents())
            if (event.type == type)
                return true;
        return false;
    }
};

void testDriver()
{
    auto& v = zeroconfVectors["pair"];
    auto blobCredential = fromHex(v["auth_data"]);
    FakeStorage storage;
    std::vector<uint8_t> reusable;
    {
        DriverRig rig(storage);
        rig.ap.accepted.push_back(blobCredential);
        reusable = rig.ap.reusable;
        rig.driver->startNetwork();
        check(rig.driver->state() == State::Pairing, "driver: no stored credential, pairing");
        check(rig.hasEvent("pairing"), "driver: pairing text event");
        rig.pair();
        rig.steps(4);
        check(rig.ap.logins.size() == 1 && rig.ap.logins[0].userName == v["user"] && rig.ap.logins[0].authData == blobCredential
                && rig.ap.logins[0].authType == std::stoul(v["auth_type"]),
            "driver: the blob's credential goes to the access point");
        check(rig.ap.logins.size() == 1 && rig.ap.logins[0].deviceId == v["device_id"], "driver: with the pairing's device id");
        check(rig.driver->state() == State::Idle, "driver: signed in, idle", stateName(rig.driver->state()));
        std::string file;
        LoginMaterial stored;
        check(storage.read(kCredentialFile, file) && decodeCredential(file, stored) && stored.userName == "canonical-user"
                && stored.authData == reusable && stored.authType == 1,
            "driver: credentials.bin holds the reusable credential and user name");
        auto snapshot = rig.driver->snapshot();
        check(snapshot.state == "idle" && snapshot.pairingText.empty() && snapshot.error.empty(), "driver: snapshot is idle with no texts",
            snapshot.state);
        check(snapshot.deviceName == kDeviceName && snapshot.retryInMs == 0, "driver: the snapshot carries the one device name", snapshot.deviceName);
        check(rig.hasEvent("state"), "driver: state events");
    }
    {
        // A restart signs in from the file with no phone.
        DriverRig rig(storage);
        rig.ap.accepted.push_back(reusable);
        rig.driver->startNetwork();
        check(rig.driver->state() == State::Connecting, "restart: signing in from the file", stateName(rig.driver->state()));
        rig.untilStoredSignIn();
        check(logged(rig.lines, "ms after the start, mDNS has its name"), "restart: the sign-in waits for mDNS to claim its name");
        rig.steps(2);
        check(rig.driver->state() == State::Idle && rig.ap.logins.size() == 1 && rig.ap.logins[0].authData == reusable
                && rig.ap.logins[0].userName == "canonical-user",
            "restart: signed in with the stored credential");
        check(rig.driver->session() && rig.driver->session()->country() == "SE", "restart: country kept");

        // Forget drops it and goes back to pairing.
        storage.write(kKnownDevicesFile, "account=0000000000000000\n");
        Biscotti::Connect::CommandRequest forget;
        forget.command = Biscotti::Connect::Command::ForgetAccount;
        check(rig.driver->command(forget), "forget: accepted");
        rig.steps(1);
        check(rig.driver->state() == State::Pairing && !storage.exists(kCredentialFile) && !storage.exists(kKnownDevicesFile), "forget: files gone, pairing",
            stateName(rig.driver->state()));
        check(rig.driver->session() && rig.driver->session()->status() == ApSession::Status::Idle, "forget: session closed");
        check(rig.driver->pairing() && rig.driver->pairing()->deviceId() == v["device_id"], "forget: the device id stays");
    }
    {
        // A Forget that can't delete the stored credential says so on the pairing screen.
        FakeStorage stuck;
        DriverRig rig(stuck);
        rig.ap.accepted.push_back(rig.ap.reusable);
        LoginMaterial old;
        old.userName = rig.ap.canonicalName;
        old.authType = 1;
        old.authData = rig.ap.reusable;
        CredentialStore(stuck, true).save(old);
        rig.driver->startNetwork();
        rig.untilStoredSignIn();
        rig.steps(2);
        check(rig.driver->state() == State::Idle, "forget: signed in before the wipe that fails", stateName(rig.driver->state()));
        stuck.setFailWipe(true);
        Biscotti::Connect::CommandRequest forget;
        forget.command = Biscotti::Connect::Command::ForgetAccount;
        rig.driver->command(forget);
        rig.steps(1);
        for (int i = 0; i < 40; ++i) {
            rig.clock.advance(100);
            rig.steps(1);
        }
        auto snapshot = rig.driver->snapshot();
        check(rig.driver->state() == State::Pairing && stuck.exists(kCredentialFile)
                && snapshot.pairingText.find("Couldn't remove the saved account.") == 0,
            "forget: a credential that stays is on the pairing screen", snapshot.pairingText);
    }
    {
        // A refused stored credential is forgotten and the page asks for the phone.
        FakeStorage refused;
        LoginMaterial old;
        old.userName = "canonical-user";
        old.authType = 1;
        old.authData = std::vector<uint8_t>(32, 0x11);
        std::string text;
        encodeCredential(old, text);
        refused.write(kCredentialFile, text);
        DriverRig rig(refused);
        rig.ap.failCode = ApError::BadCredentials;
        rig.driver->startNetwork();
        rig.untilStoredSignIn();
        rig.steps(2);
        auto snapshot = rig.driver->snapshot();
        check(rig.driver->state() == State::Pairing && !refused.exists(kCredentialFile), "repair: refused credential forgotten, pairing",
            stateName(rig.driver->state()));
        check(snapshot.pairingText.find("Choose Nintendo Wii U in Spotify on your phone.") != std::string::npos
                && snapshot.pairingText.find(apErrorText(ApError::BadCredentials)) == 0,
            "repair: the page says why and what to do", snapshot.pairingText);
        rig.ap.accepted.push_back(fromHex(v["auth_data"]));
        rig.pair();
        rig.steps(4);
        check(rig.driver->state() == State::Idle && refused.exists(kCredentialFile), "repair: pairing again signs in");
    }
    {
        // A refusal that pairing can't fix stays in error.
        FakeStorage banned;
        LoginMaterial old;
        old.userName = "canonical-user";
        old.authType = 1;
        old.authData = std::vector<uint8_t>(32, 0x11);
        std::string text;
        encodeCredential(old, text);
        banned.write(kCredentialFile, text);
        DriverRig rig(banned);
        rig.ap.failCode = ApError::ApplicationBanned;
        rig.driver->startNetwork();
        rig.untilStoredSignIn();
        rig.steps(2);
        check(rig.driver->state() == State::Error && rig.driver->snapshot().error == apErrorText(ApError::ApplicationBanned)
                && banned.exists(kCredentialFile),
            "stop: stays in error with the reason, file kept");
    }
    {
        // Persistent login off: signed in, nothing written.
        FakeStorage off;
        DriverRig rig(off, false);
        rig.ap.accepted.push_back(fromHex(v["auth_data"]));
        rig.driver->startNetwork();
        rig.pair();
        rig.steps(4);
        check(rig.driver->state() == State::Idle && !off.exists(kCredentialFile), "persist off: signed in, no credentials.bin");
        check(logged(rig.lines, "persistent login is off"), "persist off: logged");
    }
    {
        // A credential the card won't take: signed in, and the snapshot and the account event say it
        // wasn't saved, so a page that loads later shows it too.
        FakeStorage full;
        DriverRig rig(full, true);
        rig.ap.accepted.push_back(fromHex(v["auth_data"]));
        rig.driver->startNetwork();
        full.setFailWrites(true);
        rig.pair();
        rig.steps(4);
        bool told = false;
        for (auto& event : rig.driver->takeEvents())
            told = told || (event.type == "account" && event.json.find("\"loginSaveFailed\":true") != std::string::npos);
        check(rig.driver->state() == State::Idle && !full.exists(kCredentialFile) && told, "store fails: signed in, and the page is told", stateName(rig.driver->state()));
        check(rig.driver->snapshot().loginSaveFailed
                && Biscotti::Connect::snapshotJSON(rig.driver->snapshot()).find("\"loginSaveFailed\":true") != std::string::npos,
            "store fails: the snapshot says so for a page that loads now");

        // Forgetting the account clears it.
        full.setFailWrites(false);
        Biscotti::Connect::CommandRequest forget;
        forget.command = Biscotti::Connect::Command::ForgetAccount;
        check(rig.driver->command(forget), "store fails: forget accepted");
        rig.steps(1);
        bool cleared = false;
        for (auto& event : rig.driver->takeEvents())
            cleared = cleared || (event.type == "account" && event.json.find("\"loginSaveFailed\":false") != std::string::npos);
        check(!rig.driver->snapshot().loginSaveFailed && cleared, "store fails: forgetting clears it");
    }
    {
        // A credential the card takes leaves loginSaveFailed false.
        FakeStorage good;
        DriverRig rig(good, true);
        rig.ap.accepted.push_back(fromHex(v["auth_data"]));
        rig.driver->startNetwork();
        rig.pair();
        rig.steps(4);
        check(rig.driver->state() == State::Idle && good.exists(kCredentialFile) && !rig.driver->snapshot().loginSaveFailed,
            "store works: loginSaveFailed stays false", stateName(rig.driver->state()));
    }
    {
        FakeStorage kept;
        {
            DriverRig rig(kept, true, true, true);
            Biscotti::Connect::CommandRequest request;
            request.command = Biscotti::Connect::Command::SetSetting;
            request.text = "quality";
            request.number = 320;
            check(rig.driver->command(request), "a quality change is taken");
            request.text = "lyrics";
            request.number = 0;
            check(rig.driver->command(request), "a lyrics change is taken");
            request.text = "gamepad";
            request.number = 1;
            check(rig.driver->command(request), "a display mode change is taken");
            rig.steps(2);
            std::string text;
            check(kept.read("settings.txt", text) && text == "quality=320\nnormalize=1\nlyrics=0\ngamepad=1\n" && rig.driver->snapshot().settings.kept && rig.driver->snapshot().settings.gamePad,
                "a changed setting is written to settings.txt", text);
        }
        App::Config config;
        std::string text;
        kept.read("settings.txt", text);
        App::applySavedSettings(config, text);
        check(config.bitrate == 320 && config.normalize && !config.lyrics && config.gamePadPage && config.settingsKept,
            "settings.txt is read back before the page starts");
        FakeStorage off;
        {
            DriverRig rig(off, true, true, false);
            Biscotti::Connect::CommandRequest request;
            request.command = Biscotti::Connect::Command::SetSetting;
            request.text = "quality";
            request.number = 96;
            rig.driver->command(request);
            rig.steps(2);
            check(!off.exists("settings.txt"), "CONNECT_KEEP_SETTINGS=0 writes no settings.txt");
        }
    }
    {
        // A settings.txt that can't be written says so with kept.
        FakeStorage full;
        DriverRig rig(full, true, true, true);
        Biscotti::Connect::CommandRequest request;
        request.command = Biscotti::Connect::Command::SetSetting;
        request.text = "quality";
        request.number = 320;
        rig.driver->command(request);
        rig.steps(2);
        check(rig.driver->snapshot().settings.kept, "settings: kept once settings.txt is written");
        full.setFailWrites(true);
        request.number = 96;
        rig.driver->command(request);
        rig.steps(2);
        auto settings = rig.driver->snapshot().settings;
        check(!settings.kept && settings.quality == 96 && logged(rig.lines, "settings.txt wasn't written, the change lasts until the app closes"),
            "settings: a failed write takes kept away and keeps the change for this run");
        bool told = false;
        for (auto& event : rig.driver->takeEvents())
            told = told || (event.type == "commandFailed" && event.json.find("\"not-saved\"") != std::string::npos);
        check(told, "settings: and the page hears it wasn't saved");
    }
    {
        // A slow settings.txt write holds the network thread only, not the page's snapshot.
        StallStorage slow;
        DriverRig rig(slow, true, true, true);
        Biscotti::Connect::CommandRequest request;
        request.command = Biscotti::Connect::Command::SetSetting;
        request.text = "lyrics";
        request.number = 0;
        rig.driver->command(request);
        slow.stall = true;
        std::thread network([&] { rig.steps(1); });
        for (int i = 0; i < 2000 && !slow.inside; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        auto read = std::async(std::launch::async, [&] { return rig.driver->snapshot(); });
        bool quick = read.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready;
        slow.stall = false;
        network.join();
        auto during = read.get();
        check(slow.inside && quick && !during.settings.lyrics, "settings: the snapshot reads while settings.txt is being written");
        check(rig.driver->snapshot().settings.kept, "settings: and kept once it is");
    }
    {
        // Unreachable: error with the retry time, then back to connecting.
        FakeStorage kept;
        LoginMaterial old;
        old.userName = "canonical-user";
        old.authType = 1;
        old.authData = std::vector<uint8_t>(32, 0x11);
        std::string text;
        encodeCredential(old, text);
        kept.write(kCredentialFile, text);
        DriverRig rig(kept);
        rig.refuseConnect = true;
        rig.driver->startNetwork();
        rig.untilStoredSignIn();
        rig.steps(kAttemptsPerRound);
        check(rig.driver->state() == State::Error && rig.driver->snapshot().error == "Can't reach the service." && rig.driver->snapshot().retryInMs == 1000,
            "unreachable: error with the retry time", rig.driver->snapshot().error);
        rig.clock.advance(1000);
        rig.ap.accepted.push_back(old.authData);
        rig.refuseConnect = false;
        rig.steps(2);
        check(rig.driver->state() == State::Idle && rig.driver->snapshot().error.empty(), "unreachable: signed in when it comes back",
            stateName(rig.driver->state()));
    }
    {
        // retryNow ends the wait without the clock moving.
        FakeStorage kept;
        LoginMaterial old;
        old.userName = "canonical-user";
        old.authType = 1;
        old.authData = std::vector<uint8_t>(32, 0x11);
        std::string text;
        encodeCredential(old, text);
        kept.write(kCredentialFile, text);
        DriverRig rig(kept);
        rig.refuseConnect = true;
        rig.driver->startNetwork();
        rig.untilStoredSignIn();
        rig.steps(kAttemptsPerRound);
        check(rig.driver->state() == State::Error && rig.driver->snapshot().retryInMs == 1000, "retryNow: waiting on the error screen");
        rig.ap.accepted.push_back(old.authData);
        rig.refuseConnect = false;
        rig.steps(2);
        check(rig.driver->state() == State::Error, "retryNow: nothing signs in before the wait is over");
        Biscotti::Connect::CommandRequest again;
        again.command = Biscotti::Connect::Command::RetryNow;
        check(rig.driver->command(again), "retryNow: accepted");
        rig.steps(2);
        check(rig.driver->state() == State::Idle && rig.driver->snapshot().error.empty() && logged(rig.lines, "the page asked to try again now"),
            "retryNow: signed in without the clock moving", stateName(rig.driver->state()));
    }
}

// The driver with the Connect device: the page's state and snapshot follow the dealer's commands.
size_t linesWith(const std::vector<std::string>& lines, const char* text)
{
    return std::count_if(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
}

// Attempts on the sign-in thread, with the FakeExecutor standing in for it: step() only starts an
// attempt and picks up how it went, a slow connect costs the caller nothing, a sign-in with the same
// credential joins the attempt, one with another credential replaces it, a drop during the login
// goes to the next attempt, and an attempt the executor drops unrun doesn't hold up close().
void testOffThread()
{
    Rig rig;
    FakeExecutor executor;
    rig.ap.accepted.push_back(testLogin().authData);
    rig.ap.accepted.push_back(rig.ap.reusable);
    rig.ap.connectDelayMs = 4000;
    ApSession::Options options = rig.options();
    options.executor = &executor;
    ApSession session(rig.connector, rig.http, rig.clock, rig.random, options, rig.callbacks());
    LoginMaterial login = testLogin();
    session.signIn(login);
    uint64_t before = rig.clock.monotonicMs();
    steps(session, 3);
    check(executor.pending(Row::ApSignIn) == 1 && session.attemptRunning() && rig.connector.attempts().empty()
            && rig.clock.monotonicMs() == before && session.status() == ApSession::Status::Connecting,
        "off thread: step() posts one attempt and doesn't run it");
    executor.run(Row::ApSignIn);
    check(rig.connector.attempts().size() == 1 && rig.clock.monotonicMs() >= before + 4000 && session.status() == ApSession::Status::Connecting,
        "off thread: the slow connect runs on the sign-in thread, and the status waits for step()");
    session.step(50);
    check(session.status() == ApSession::Status::Ready && !session.attemptRunning() && rig.stored.size() == 1
            && logged(rig.lines, "ms on the sign-in thread"),
        "off thread: the next step() picks up the welcome");

    // A drop, then a second sign-in with the same credential while the attempt runs: one attempt.
    rig.clock.advance(kShortSessionMs);
    rig.ap.closeConnection();
    steps(session, 2);
    check(session.status() == ApSession::Status::Connecting && executor.pending(Row::ApSignIn) == 1, "off thread: a drop posts one attempt");
    LoginMaterial again;
    again.userName = rig.stored[0].userName;
    again.authType = rig.stored[0].authType;
    again.authData = rig.stored[0].authData;
    size_t lines = rig.lines.size();
    session.signIn(again);
    session.step(50);
    check(executor.pending(Row::ApSignIn) == 1 && again.authData.empty() && logged(rig.lines, "same credential is under way, joined it")
            && !logged(std::vector<std::string>(rig.lines.begin() + static_cast<long>(lines), rig.lines.end()), "ap: signing in"),
        "off thread: a second request with the same credential joins the attempt");
    int connections = rig.ap.connections;
    executor.run(Row::ApSignIn);
    session.step(50);
    check(session.status() == ApSession::Status::Ready && rig.ap.connections == connections + 1,
        "off thread: and one connection serves both");

    // Another credential while an attempt runs: that attempt is dropped and the new one goes next.
    rig.clock.advance(kShortSessionMs);
    rig.ap.closeConnection();
    steps(session, 2);
    LoginMaterial other = testLogin();
    session.signIn(other);
    check(logged(rig.lines, "that attempt is dropped when it ends"), "off thread: a new login cancels the running attempt");
    connections = rig.ap.connections;
    executor.run(Row::ApSignIn);
    session.step(50);
    check(logged(rig.lines, "a newer sign-in replaced it") && rig.ap.connections == connections && session.status() == ApSession::Status::Connecting,
        "off thread: the canceled attempt never connects and its result is dropped");
    session.step(50);
    executor.run(Row::ApSignIn);
    session.step(50);
    check(session.status() == ApSession::Status::Ready && rig.ap.logins.back().authData == testLogin().authData,
        "off thread: the next attempt signs in with the new login");

    // The server closes during the login: the attempt fails and the next one signs in.
    rig.ap.mode = FakeAp::Mode::DropDuringLogin;
    rig.clock.advance(kShortSessionMs);
    rig.ap.closeConnection();
    steps(session, 2);
    executor.run(Row::ApSignIn);
    session.step(50);
    check(session.status() == ApSession::Status::Connecting && session.attempts() == 1 && logged(rig.lines, "closed while waiting for the welcome"),
        "off thread: a drop during the login counts as a failed attempt");
    rig.ap.mode = FakeAp::Mode::Normal;
    session.step(50);
    executor.run(Row::ApSignIn);
    session.step(50);
    check(session.status() == ApSession::Status::Ready, "off thread: and the next attempt signs in");

    // Shutdown with an attempt the executor never ran: close() doesn't wait for it.
    rig.clock.advance(kShortSessionMs);
    rig.ap.closeConnection();
    steps(session, 2);
    check(session.attemptRunning(), "off thread: an attempt is posted before the shutdown");
    executor.stop();
    session.close();
    check(session.status() == ApSession::Status::Idle && !session.attemptRunning(), "off thread: close() after the executor dropped the attempt");
}

// The sign-in thread for real: a connect that hangs leaves step() free, and close() during it
// cancels the attempt and waits for it to end before it returns.
class ThreadExecutor : public Executor {
public:
    ~ThreadExecutor() override { stop(); }
    bool post(Row, std::function<void()> job) override
    {
        std::lock_guard<std::mutex> locker(m_lock);
        if (m_stopped)
            return false;
        m_threads.emplace_back(std::move(job));
        return true;
    }
    void stop() override
    {
        std::vector<std::thread> threads;
        {
            std::lock_guard<std::mutex> locker(m_lock);
            m_stopped = true;
            threads.swap(m_threads);
        }
        for (auto& thread : threads)
            thread.join();
    }

private:
    std::mutex m_lock;
    std::vector<std::thread> m_threads;
    bool m_stopped { false };
};

void testOffThreadHang()
{
    Rig rig;
    rig.ap.accepted.push_back(testLogin().authData);
    // apresolve is asked for before the connect, on the sign-in thread too.
    std::mutex lock;
    std::vector<std::string> lines;
    ApSession::Callbacks callbacks;
    callbacks.log = [&](const std::string& line) {
        std::lock_guard<std::mutex> locker(lock);
        lines.push_back(line);
    };
    ThreadExecutor executor;
    ApSession::Options options = rig.options();
    options.executor = &executor;
    auto session = std::make_unique<ApSession>(rig.connector, rig.http, rig.clock, rig.random, options, callbacks);
    rig.ap.hold();
    LoginMaterial login = testLogin();
    session->signIn(login);
    session->step(50);
    for (int i = 0; i < 2000 && !rig.ap.holding(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    int steps = 0;
    for (; steps < 100; ++steps)
        session->step(50);
    check(rig.ap.holding() && steps == 100 && session->attemptRunning() && session->status() == ApSession::Status::Connecting,
        "hang: step() keeps returning while the connect hangs on the sign-in thread");
    std::thread releaser([&rig] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        rig.ap.release();
    });
    session->close();
    releaser.join();
    bool waited = false, ended = false;
    {
        std::lock_guard<std::mutex> locker(lock);
        for (auto& line : lines) {
            waited |= line.find("closing, waiting for the attempt on the sign-in thread to end") != std::string::npos;
            ended |= line.find("the sign-in thread's attempt ended") != std::string::npos;
        }
    }
    check(waited && ended && !session->attemptRunning() && session->status() == ApSession::Status::Idle && rig.ap.logins.empty(),
        "hang: close() during the hang cancels the attempt and waits for it, with no login sent");
    session.reset();
    executor.stop();
    check(true, "hang: the session and the thread go in that order");
}

// The driver through a reconnect with the attempt held on the sign-in thread: mDNS answers, the
// dealer pings and answers a phone's command, the page shows the chip the whole time, and stopping
// the network in the middle is clean.
void testDriverOffThread()
{
    auto& v = zeroconfVectors["pair"];
    FakeStorage storage;
    FakeClock clock;
    FakeRandom random;
    FakeSpotify spotify(clock);
    FakeDealerConnector tls(clock);
    FakePlayer player(clock);
    FakeUdpSocket udp;
    FakeTcpListener listener;
    FakeExecutor executor;
    FakeAp ap(clock, apVectors["rsa"]);
    FakeTcpConnector connector([&](const std::string&, uint16_t) -> std::unique_ptr<TcpStream> { return ap.connect(); });
    ap.accepted.push_back(ap.reusable);
    spotify.userName = ap.canonicalName;
    spotify.credential = ap.reusable;
    storage.write(kDeviceIdFile, v["device_id"] + "\n");
    spotify.deviceId = v["device_id"];
    SessionDriver::Options options;
    options.pairing.deviceName = "Nintendo Wii U";
    options.pairing.address = "192.0.2.10";
    options.pairing.privateKey = fromHex(v["device_private"]);
    options.session.serverModulus = ap.modulus();
    options.softwareVersion = "test";
    SessionDriver::Parts parts { udp, listener, connector, spotify, clock, random, storage };
    parts.tls = &tls;
    parts.player = &player;
    parts.executor = &executor;
    std::vector<std::string> lines;
    SessionDriver driver(parts, options, [&](const std::string& line) {
        lines.push_back(line);
        allLines.push_back(line);
    });
    auto steps = [&](int count, bool runAttempts) {
        for (int i = 0; i < count; ++i) {
            driver.stepNetwork(50);
            if (runAttempts)
                executor.run(Row::ApSignIn);
        }
    };
    LoginMaterial stored;
    stored.userName = ap.canonicalName;
    stored.authType = 1;
    stored.authData = ap.reusable;
    CredentialStore(storage, true).save(stored);
    driver.startNetwork();
    for (int i = 0; i < 200 && driver.state() != State::Idle; ++i) {
        clock.advance(100);
        steps(1, true);
    }
    check(driver.state() == State::Idle && driver.snapshot().state == "idle", "off thread driver: signed in and on the list",
        stateName(driver.state()));

    clock.advance(kShortSessionMs);

    ap.closeConnection();
    steps(3, false);
    check(driver.session()->attemptRunning() && driver.snapshot().state == "reconnecting" && logged(lines, "reconnecting quietly"),
        "off thread driver: the drop shows the chip with the attempt on the sign-in thread", driver.snapshot().state);
    const MdnsResponder* mdns = driver.pairing()->responder();
    unsigned answered = mdns->stats().answered;
    Dns::Message question;
    question.questions.push_back({ "_spotify-connect._tcp.local", Dns::PTR, Dns::kClassIn, true });
    auto bytes = Dns::write(question);
    udp.deliver({ "192.0.2.50", 5353 }, std::string(bytes.begin(), bytes.end()));
    steps(1, false);
    check(mdns->stats().answered == answered + 1, "off thread driver: mDNS answers a phone's query during the attempt");
    int pings = tls.link().pings;
    tls.link().sendText("{\"type\":\"request\",\"key\":\"during-1\",\"message_ident\":\"hm://connect-state/v1/player/command\",\"payload\":"
                        "{\"message_id\":7,\"sent_by_device_id\":\"phone-1\",\"command\":{\"endpoint\":\"pause\"}}}");
    for (int i = 0; i < 35; ++i) {
        clock.advance(1000);
        steps(1, false);
    }
    check(tls.link().pings > pings && !tls.link().closed, "off thread driver: the dealer keeps pinging through a 35 s attempt");
    check(tls.link().replies().count("during-1") == 1, "off thread driver: a phone's command in that window is answered");
    check(driver.session()->attemptRunning() && driver.snapshot().state == "reconnecting" && driver.state() == State::Idle,
        "off thread driver: the chip stays while the attempt runs", driver.snapshot().state);
    steps(2, true);
    steps(3, false);
    check(driver.snapshot().state == "idle" && logged(lines, "the page never left") && !driver.session()->attemptRunning(),
        "off thread driver: the welcome takes the chip away", driver.snapshot().state);

    // Stopping the network with an attempt running, in main's order: the network thread's
    // stopNetwork waits for the attempt, then the executor stops.
    clock.advance(kShortSessionMs);
    ap.closeConnection();
    steps(3, false);
    check(driver.session()->attemptRunning(), "off thread driver: an attempt runs at the shutdown");
    executor.run(Row::ApSignIn);
    driver.stopNetwork();
    executor.stop();
    check(!driver.session() && !driver.pairing(), "off thread driver: the network stops cleanly during a reconnect");
}

void testDriverConnect()
{
    auto& v = zeroconfVectors["pair"];
    FakeStorage storage;
    FakeClock clock;
    FakeRandom random;
    FakeSpotify spotify(clock);
    FakeDealerConnector tls(clock);
    FakePlayer player(clock);
    FakeUdpSocket udp;
    FakeTcpListener listener;
    FakeAp ap(clock, apVectors["rsa"]);
    bool apDown = false;
    FakeTcpConnector connector([&](const std::string&, uint16_t) -> std::unique_ptr<TcpStream> {
        return apDown ? nullptr : ap.connect();
    });
    ap.accepted.push_back(fromHex(v["auth_data"]));
    ap.accepted.push_back(ap.reusable);
    spotify.userName = ap.canonicalName;
    spotify.credential = ap.reusable;
    storage.write(kDeviceIdFile, v["device_id"] + "\n");
    spotify.deviceId = v["device_id"];
    SessionDriver::Options options;
    options.pairing.deviceName = "Nintendo Wii U";
    options.pairing.address = "192.0.2.10";
    options.pairing.privateKey = fromHex(v["device_private"]);
    options.session.serverModulus = ap.modulus();
    options.softwareVersion = "test";
    // Song 1's video plays and Song 2's doesn't; the app itself passes no check.
    options.video = true;
    options.videoShape = true;
    options.videoPlayable = [](const std::vector<uint8_t>& gid, VideoStream& stream) {
        if (gid.empty() || gid[0] != 0x51)
            return false;
        stream.url = "http://127.0.0.1:1/invented.mp4";
        stream.mime = "video/mp4";
        return true;
    };
    spotify.videoGids[fakeTrackUri(1)] = std::vector<uint8_t>(16, 0x51);
    spotify.videoGids[fakeTrackUri(2)] = std::vector<uint8_t>(16, 0x52);
    spotify.videoGids[fakeTrackUri(3)] = std::vector<uint8_t>();
    SessionDriver::Parts parts { udp, listener, connector, spotify, clock, random, storage };
    parts.tls = &tls;
    parts.player = &player;
    SessionDriver driver(parts, options, [](const std::string& line) { allLines.push_back(line); });
    auto steps = [&](int count) {
        for (int i = 0; i < count; ++i)
            driver.stepNetwork(50);
    };
    std::vector<std::string> seen;
    std::vector<Biscotti::Connect::Event> videoEvents;
    // Lyrics events are kept whichever take() gets them, since when they come follows the fake clock.
    std::vector<Biscotti::Connect::Event> lyricsEvents;
    std::string lastPosition;
    auto take = [&] {
        for (auto& event : driver.takeEvents()) {
            seen.push_back(event.type);
            if (event.type == "position")
                lastPosition = event.json;
            if (event.type == "lyrics" || event.type == "lyricsState")
                lyricsEvents.push_back(event);
            if (event.type == "videoState" || event.type == "videoStream")
                videoEvents.push_back(event);
        }
    };
    auto saw = [&](const char* type) { return std::find(seen.begin(), seen.end(), type) != seen.end(); };

    LoginMaterial stored;
    stored.userName = ap.canonicalName;
    stored.authType = 1;
    stored.authData = ap.reusable;
    CredentialStore(storage, true).save(stored);
    size_t linesBefore = allLines.size();
    driver.startNetwork();
    // A start with a stored credential signs in once mDNS has claimed its name.
    for (int i = 0; i < 60 && std::none_of(allLines.begin() + static_cast<long>(linesBefore), allLines.end(), [](const std::string& line) {
             return line.find("signing in from the stored credential") != std::string::npos;
         }); ++i) {
        clock.advance(100);
        steps(1);
    }
    steps(1);
    check(driver.state() == State::Connecting && driver.device() && spotify.puts.empty(),
        "connect: the access point's welcome starts the device and the state waits for it", stateName(driver.state()));
    for (int i = 0; i < 100 && driver.state() != State::Idle; ++i)
        steps(1);
    check(driver.state() == State::Idle && spotify.puts.size() == 1 && spotify.puts[0].reason == 3, "connect: idle once the device is on the list");
    take();
    auto snapshot = driver.snapshot();
    check(snapshot.devices.size() == 2 && snapshot.devices[0].kind == "smartphone" && snapshot.devices[1].kind == "speaker" && saw("devices"),
        "connect: the snapshot lists the account's other devices");

    // Another device takes the music and the cluster stops naming the speaker: its id comes as the name.
    auto sendCluster = [&](const std::string& active, const std::vector<FakeDevice>& devices) {
        ProtoWriter wrapped;
        wrapped.bytes(1, encodeFakeCluster(active, clock.unixMs() + 1000, devices));
        wrapped.varint(2, 2);
        auto payload = wrapped.data();
        tls.link().sendText("{\"type\":\"message\",\"uri\":\"hm://connect-state/v1/cluster\",\"headers\":{},\"payloads\":[\""
            + base64Encode(payload.data(), payload.size()) + "\"]}");
        steps(3);
    };
    sendCluster("phone-1", { { "phone-1", "Phone", 3 }, { "speaker-1", "speaker-1", 4 }, { v["device_id"], "Nintendo Wii U", 9 } });
    snapshot = driver.snapshot();
    check(snapshot.hasElsewhere && snapshot.elsewhere.deviceId == "phone-1" && !snapshot.hasTrack,
        "connect: another device plays and this one has no track");
    check(snapshot.devices.size() == 2 && snapshot.devices[1].name == "Kitchen" && snapshot.devices[0].name == "Phone",
        "connect: a device that comes back without its name keeps the one it had", snapshot.devices.size() == 2 ? snapshot.devices[1].name : std::string("?"));
    std::string knownText;
    check(storage.read(kKnownDevicesFile, knownText) && knownText.find("speaker-1=4,Kitchen\n") != std::string::npos
            && knownText.compare(0, 8, "account=") == 0 && knownText.find(spotify.userName) == std::string::npos,
        "connect: the names are written to devices.txt, under a hash of the account");
    // The page's "play here" with no track on this device asks connect-state to move the music.
    int asked = spotify.count("/connect-state/v1/connect/transfer/from/phone-1/to/");
    Biscotti::Connect::CommandRequest back;
    back.command = Biscotti::Connect::Command::Transfer;
    check(driver.command(back), "connect: the page's transfer back is taken while this device has no track");
    steps(3);
    check(spotify.count("/connect-state/v1/connect/transfer/from/phone-1/to/") == asked + 1,
        "connect: and asks connect-state to move the music here");
    // connect-state calls the move already delivered (410): taken, and the page hears of a failure only if nothing arrives.
    spotify.transferAnswer = 410;
    driver.takeEvents();
    check(driver.command(back), "connect: a 410 for the page's transfer is taken");
    steps(3);
    auto transferFailed = [&] {
        for (auto& event : driver.takeEvents())
            if (event.type == "commandFailed" && event.json == "{\"command\":\"transfer\",\"reason\":\"no-device\"}")
                return true;
        return false;
    };
    check(!transferFailed(), "connect: and the page hears of nothing while it is on its way");
    clock.advance(kTransferArriveMs + 1000);
    steps(3);
    check(transferFailed(), "connect: but is told when no transfer arrives");
    spotify.transferAnswer = 200;
    sendCluster("", spotify.allDevices());

    std::vector<std::string> list = { fakeTrackUri(1), fakeTrackUri(2), fakeTrackUri(3), fakeTrackUri(4) };
    ProtoWriter current;
    current.string(1, list[0]);
    for (auto& flag : std::vector<std::pair<std::string, std::string>> { { "associated_video_id", "QZ7xvideo-id-0000000001" }, { "video_rendering_enabled", "true" } }) {
        ProtoWriter item;
        item.string(1, flag.first);
        item.string(2, flag.second);
        current.message(3, item);
    }
    ProtoWriter playback;
    playback.varint(1, clock.unixMs());
    playback.message(5, current);
    ProtoWriter page;
    for (auto& uri : list) {
        ProtoWriter track;
        track.string(1, uri);
        page.message(4, track);
    }
    ProtoWriter context;
    context.string(1, "spotify:album:0000000000000000000001");
    context.message(5, page);
    ProtoWriter session;
    session.message(2, context);
    ProtoWriter transfer;
    transfer.message(2, playback);
    transfer.message(3, session);
    std::string command = "{\"message_id\":1,\"sent_by_device_id\":\"phone-1\",\"command\":{\"endpoint\":\"transfer\",\"data\":\""
        + base64Encode(transfer.data().data(), transfer.data().size()) + "\"}}";
    auto lyricsPath = [](const std::string& uri) {
        return "/color-lyrics/v2/track/" + uri.substr(uri.rfind(':') + 1) + "?format=json&vocalRemoval=false&market=from_token";
    };
    spotify.contexts[lyricsPath(list[0])] = "{\"lyrics\":{\"syncType\":\"LINE_SYNCED\",\"lines\":[{\"startTimeMs\":\"1000\",\"words\":\"Line one\"},"
        "{\"startTimeMs\":\"4000\",\"words\":\"Line two\"}],\"providerDisplayName\":\"Test Lyrics Co\"},\"colors\":{\"background\":-1}}";
    tls.link().sendText("{\"type\":\"request\",\"key\":\"t1\",\"message_ident\":\"hm://connect-state/v1/player/command\",\"payload\":" + command + "}");
    steps(10);
    take();
    snapshot = driver.snapshot();
    check(driver.state() == State::Playing && snapshot.state == "playing" && snapshot.hasTrack && snapshot.track.id == list[0]
            && snapshot.track.title == "Song 1" && snapshot.track.artist == "Artist 1" && snapshot.track.durationMs == 201000,
        "connect: a transfer plays, and the page gets the track's metadata", snapshot.track.title);
    check(snapshot.queue.size() == 4 && snapshot.queue[2].title == "Song 3" && saw("track") && saw("queue"), "connect: and the queue");
    steps(30);
    take();
    check(saw("position") && driver.snapshot().positionMs > 0, "connect: the position moves");
    steps(3);
    take();
    size_t builtBefore = driver.eventsBuilt();
    clock.advance(1100);
    steps(1);
    take();
    check(saw("position") && driver.eventsBuilt() - builtBefore == 1, "connect: a clock tick builds only the position event",
        std::to_string(driver.eventsBuilt() - builtBefore));
    auto serialOf = [](const std::string& json) {
        auto at = json.find("\"serial\":");
        return at == std::string::npos ? -1L : std::stol(json.substr(at + 9));
    };
    long serialBefore = serialOf(lastPosition);
    clock.advance(1100);
    steps(1);
    take();
    check(serialBefore >= 0 && serialOf(lastPosition) == serialBefore, "connect: position events carry a serial that a tick leaves alone", lastPosition);
    seen.clear();
    Biscotti::Connect::CommandRequest seekHere;
    seekHere.command = Biscotti::Connect::Command::Seek;
    seekHere.number = static_cast<double>(driver.snapshot().positionMs);
    check(driver.command(seekHere), "connect: a seek to where it is");
    steps(1);
    take();
    check(saw("position") && serialOf(lastPosition) == serialBefore + 1, "connect: a seek sends a position event with the next serial", lastPosition);

    // Lyrics: loading at once, then the answer once the track has played a while.
    auto takeLyrics = [&] {
        for (auto& event : driver.takeEvents()) {
            if (event.type == "lyrics" || event.type == "lyricsState")
                lyricsEvents.push_back(event);
            if (event.type == "videoState" || event.type == "videoStream")
                videoEvents.push_back(event);
        }
    };
    auto lyricsSaw = [&](const char* type, const std::string& uri, const char* text) {
        return std::any_of(lyricsEvents.begin(), lyricsEvents.end(), [&](const Biscotti::Connect::Event& e) {
            return e.type == type && e.json.find("\"trackId\":\"" + uri + "\"") != std::string::npos && e.json.find(text) != std::string::npos;
        });
    };
    for (int i = 0; i < 40 && !lyricsSaw("lyrics", list[0], ""); ++i) {
        clock.advance(100);
        steps(1);
        takeLyrics();
    }
    check(lyricsSaw("lyrics", list[0], "\"synced\":true") && lyricsSaw("lyrics", list[0], "{\"t\":4000,\"text\":\"Line two\"}")
            && lyricsSaw("lyricsState", list[0], "\"ready\"") && linesWith(allLines, "lyrics: found, plain form, status 200, 2 lines, line"),
        "connect: the playing track's synced lyrics reach the page");
    lyricsEvents.clear();
    driver.pageReloaded();
    for (int i = 0; i < 5 && !lyricsSaw("lyrics", list[0], ""); ++i) {
        steps(1);
        takeLyrics();
    }
    check(lyricsSaw("lyrics", list[0], "{\"t\":4000,\"text\":\"Line two\"}") && lyricsSaw("lyricsState", list[0], "\"ready\""),
        "connect: a page that loaded again gets the playing track's lyrics again");
    // Video: ready for the track whose video plays, with the stream only once the page asks.
    auto videoSaw = [&](const char* type, const std::string& uri, const char* text) {
        return std::any_of(videoEvents.begin(), videoEvents.end(), [&](const Biscotti::Connect::Event& e) {
            return e.type == type && e.json.find("\"trackId\":\"" + uri + "\"") != std::string::npos && e.json.find(text) != std::string::npos;
        });
    };
    check(videoSaw("videoState", list[0], "\"ready\"") && !videoSaw("videoStream", list[0], ""),
        "connect: a track whose video plays is ready, and no stream goes out unasked");
    check(videoSaw("videoState", list[0], "\"auto\":true") && videoSaw("videoState", list[0], "\"fullscreen\":true"),
        "connect: a track a transfer started says it opens by itself, full screen");
    // CONNECT_VIDEO_SHAPE: a flags line per track, with the video id's length and four characters and nothing else of it, and the ask's result.
    check(linesWith(allLines, "shape: track 1: associated_video_id present, length 23, first 4 chars QZ7x; video_rendering_enabled true; field 38 present; from transfer current track") == 1
            && linesWith(allLines, "shape: track 1: video path extended-metadata ask ready, 1 original_video message(s), asked now") == 1,
        "connect: CONNECT_VIDEO_SHAPE logs the transfer track's flags with field 38 present, and the ask's result");
    bool leaked = false;
    for (auto& line : allLines)
        leaked = leaked || line.find("video-id-0000") != std::string::npos;
    check(!leaked, "connect: and the video id's tail is in no line");
    Biscotti::Connect::CommandRequest showVideo;
    showVideo.command = Biscotti::Connect::Command::Video;
    showVideo.flag = true;
    check(driver.command(showVideo), "connect: the page's video is taken");
    steps(1);
    takeLyrics();
    check(videoSaw("videoStream", list[0], "\"url\":\"http://127.0.0.1:1/invented.mp4\"") && linesWith(allLines, "video: showing the video for") == 1
            && linesWith(allLines, "video: 1 video(s), the first, 51515151") == 1,
        "connect: then the stream reaches the page, and the log names the marker");
    // A skip while the next track's lyrics are being asked for drops that answer.
    Biscotti::Connect::CommandRequest skip;
    skip.command = Biscotti::Connect::Command::Next;
    spotify.contexts[lyricsPath(list[1])] = spotify.contexts[lyricsPath(list[0])];
    spotify.onGet = [&](const std::string& path) {
        if (path == lyricsPath(list[1]))
            driver.command(skip);
    };
    lyricsEvents.clear();
    check(driver.command(skip), "connect: next is taken while lyrics are shown");
    for (int i = 0; i < 60 && !lyricsSaw("lyricsState", list[2], "\"none\""); ++i) {
        clock.advance(100);
        steps(1);
        takeLyrics();
    }
    spotify.onGet = nullptr;
    check(videoSaw("videoState", list[1], "\"marked\"") && !videoSaw("videoState", list[1], "\"ready\"") && !videoSaw("videoStream", list[1], "")
            && videoSaw("videoState", list[2], "\"none\""),
        "connect: a video with no stream here is marked and a plain track is none, and neither sends a stream");
    check(linesWith(allLines, "shape: track 3: associated_video_id absent, length 0, first 4 chars none; video_rendering_enabled absent; field 38 absent; from no message") == 1
            && linesWith(allLines, "extended-metadata ask none, 0 original_video message(s)") == 1 && linesWith(allLines, "extended-metadata ask marked, 1 original_video message(s)") >= 1,
        "connect: CONNECT_VIDEO_SHAPE: a track no message described says so, a plain track has no field 38 and a video with no stream is marked");
    check(videoSaw("videoState", list[1], "\"auto\":false") && videoSaw("videoState", list[2], "\"auto\":false"),
        "connect: a track the page's own skip started says it does not open by itself");
    showVideo.flag = true;
    driver.command(showVideo);
    steps(1);
    takeLyrics();
    check(!videoSaw("videoStream", list[2], "") && linesWith(allLines, "video: the page asked to show a video the playing track has no stream for") == 1,
        "connect: a show for a track with no stream is refused in the log and sends nothing");
    check(linesWith(allLines, "video: dropped") == 0, "connect: video has no dropped answers");
    check(lyricsSaw("lyricsState", list[1], "\"loading\"") && !lyricsSaw("lyrics", list[1], "") && !lyricsSaw("lyricsState", list[1], "\"ready\"")
            && linesWith(allLines, "lyrics: dropped an answer, the track changed") == 1,
        "connect: a skip while lyrics are asked for drops the answer");
    check(lyricsSaw("lyricsState", list[2], "\"loading\"") && lyricsSaw("lyricsState", list[2], "\"none\"") && !lyricsSaw("lyrics", list[2], ""),
        "connect: a track whose lyrics 404 says none, quietly");
    // A 500 says error, is asked again kLyricsRetries times, then says failed.
    spotify.lyricsAnswer = 500;
    lyricsEvents.clear();
    size_t lyricsAsks = 0;
    auto countAsks = [&] {
        size_t n = 0;
        for (auto& r : spotify.requests)
            n += r.url.find("/color-lyrics/v2/track/" + list[3].substr(14)) != std::string::npos;
        return n;
    };
    check(driver.command(skip), "connect: next is taken for the lyrics retry");
    for (int i = 0; i < 600 && !lyricsSaw("lyricsState", list[3], "\"failed\""); ++i) {
        clock.advance(100);
        steps(1);
        takeLyrics();
    }
    lyricsAsks = countAsks();
    spotify.lyricsAnswer = 0;
    check(lyricsSaw("lyricsState", list[3], "\"error\"") && lyricsSaw("lyricsState", list[3], "\"failed\"") && lyricsAsks == 1 + kLyricsRetries
            && linesWith(allLines, "lyrics: asking again in 20 s") == kLyricsRetries,
        "connect: a lyrics error is asked again, then gives up", std::to_string(lyricsAsks));

    // Waiting on audio is the page's buffering, and its buttons still work.
    player.setBuffering(true);
    steps(3);
    check(driver.snapshot().state == "buffering", "connect: waiting on audio shows as buffering", driver.snapshot().state);
    Biscotti::Connect::CommandRequest pause;
    pause.command = Biscotti::Connect::Command::Pause;
    check(driver.command(pause), "connect: the page's pause is taken while buffering");
    player.setBuffering(false);
    steps(10);
    check(driver.state() == State::Paused && spotify.puts.back().paused, "connect: and pauses here and on the phone");

    // A player that stops on a failure says paused with the reason, not that it is skipping.
    Biscotti::Connect::CommandRequest play;
    play.command = Biscotti::Connect::Command::Play;
    check(driver.command(play), "connect: the page's play is taken");
    steps(5);
    player.down = true;
    steps(5);
    check(driver.state() == State::Paused && driver.snapshot().state == "paused" && driver.snapshot().error == "The audio player didn't start",
        "connect: a player that can't start shows paused with the reason", driver.snapshot().state);
    player.down = false;
    check(driver.command(play), "connect: play after it");
    steps(5);
    check(driver.command(pause), "connect: and pause again");
    steps(10);
    check(driver.state() == State::Paused && driver.snapshot().error.empty(), "connect: the reason goes once it plays", driver.snapshot().error);

    Biscotti::Connect::CommandRequest like;
    like.command = Biscotti::Connect::Command::Like;
    like.text = list[0];
    like.flag = true;
    seen.clear();
    check(driver.command(like), "connect: the page's like is taken");
    steps(5);
    take();
    check(spotify.liked.count(list[0]) && driver.snapshot().liked == std::vector<std::string> { list[0] } && saw("liked"), "connect: like goes to the collection and the snapshot");
    check(saw("likeDone"), "connect: and the page hears that like went through");

    // The phone likes the second song after the first lookup said no, then sends it over. The current
    // song is asked again, so the snapshot carries the heart.
    check(!spotify.liked.count(list[1]) && driver.snapshot().liked == std::vector<std::string> { list[0] }, "connect: the second song is not liked yet");
    spotify.liked.insert(list[1]);
    ProtoWriter secondCurrent;
    secondCurrent.string(1, list[1]);
    ProtoWriter secondPlayback;
    secondPlayback.varint(1, clock.unixMs());
    secondPlayback.message(5, secondCurrent);
    ProtoWriter secondTransfer;
    secondTransfer.message(2, secondPlayback);
    secondTransfer.message(3, session);
    seen.clear();
    tls.link().sendText("{\"type\":\"request\",\"key\":\"t2\",\"message_ident\":\"hm://connect-state/v1/player/command\",\"payload\":"
        "{\"message_id\":2,\"sent_by_device_id\":\"phone-1\",\"command\":{\"endpoint\":\"transfer\",\"data\":\""
        + base64Encode(secondTransfer.data().data(), secondTransfer.data().size()) + "\"}}}");
    steps(10);
    take();
    auto likedNow = driver.snapshot().liked;
    check(driver.snapshot().track.id == list[1] && std::find(likedNow.begin(), likedNow.end(), list[1]) != likedNow.end() && saw("liked"),
        "connect: a transfer of a song liked on the phone since the first lookup shows it liked", std::to_string(likedNow.size()));
    check(driver.command(pause), "connect: and the page pauses it again");
    steps(10);
    check(driver.state() == State::Paused, "connect: paused again", stateName(driver.state()));

    // A command taken and then turned down: a commandFailed event with its name and a reason class,
    // and the log has those two and nothing from the request.
    struct Failing {
        Biscotti::Connect::Command command;
        const char* text;
        const char* json;
    };
    Failing failing[] = {
        { Biscotti::Connect::Command::Transfer, "", "{\"command\":\"transfer\",\"reason\":\"no-device\"}" },
        { Biscotti::Connect::Command::AddToQueue, "spotify:show:0000000000000000000009", "{\"command\":\"addToQueue\",\"reason\":\"not-playable\"}" },
        { Biscotti::Connect::Command::Repeat, "sideways", "{\"command\":\"repeat\",\"reason\":\"unknown\"}" },
        { Biscotti::Connect::Command::Like, "spotify:playlist:0000000000000000000001", "{\"command\":\"like\",\"reason\":\"unknown\",\"uri\":\"spotify:playlist:0000000000000000000001\"}" },
    };
    for (auto& f : failing) {
        driver.takeEvents();
        size_t from = allLines.size();
        Biscotti::Connect::CommandRequest request;
        request.command = f.command;
        request.text = f.text;
        bool taken = driver.command(request);
        steps(1);
        std::string json;
        for (auto& event : driver.takeEvents())
            if (event.type == "commandFailed")
                json = event.json;
        std::string line;
        for (size_t i = from; i < allLines.size(); ++i)
            if (allLines[i].find("driver: the page's") != std::string::npos)
                line = allLines[i];
        bool leaked = *f.text && line.find(f.text) != std::string::npos;
        check(taken && json == f.json && !line.empty() && !leaked, (std::string("command failed: ") + f.json).c_str(), json + " / " + line);
    }

    // A catalog request from the page is answered on the network thread as a catalog event.
    Biscotti::Connect::CatalogRequest albumRequest;
    albumRequest.kind = "album";
    albumRequest.uri = "spotify:album:0000000000000000000001";
    uint32_t catalogId = driver.catalog(albumRequest);
    check(catalogId > 0, "connect: the page's catalog request is taken");
    std::string catalogJson;
    for (int i = 0; i < 5 && catalogJson.empty(); ++i) {
        steps(1);
        for (auto& event : driver.takeEvents())
            if (event.type == "catalog")
                catalogJson = event.json;
    }
    JsonValue catalogEvent;
    check(parseJson(catalogJson, catalogEvent) && catalogEvent["id"].integer() == catalogId && catalogEvent["kind"].string() == "album"
            && catalogEvent.has("ok"),
        "connect: and answered as a catalog event with its id", catalogJson.substr(0, 120));
    uint32_t more = 0;
    for (int i = 0; i < 9; ++i)
        more = driver.catalog(albumRequest);
    check(more == 0, "connect: past eight waiting, catalog requests are refused");
    steps(10);
    driver.takeEvents();
    Biscotti::Connect::CommandRequest playContext;
    playContext.command = Biscotti::Connect::Command::PlayContext;
    playContext.text = "spotify:album:0000000000000000000001";
    check(driver.command(playContext), "connect: the page's playContext is taken");

    // The access point drops mid-track: the page stays where it is with the chip, and signs in again behind it.
    auto lineCount = [](const char* text) {
        return std::count_if(allLines.begin(), allLines.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
    };
    size_t connections = ap.connections;
    seen.clear();
    clock.advance(kShortSessionMs);
    ap.closeConnection();
    steps(1);
    check(driver.state() == State::Paused && driver.snapshot().state == "reconnecting" && lineCount("reconnecting quietly") == 1,
        "connect: an access point drop keeps the state and shows the chip", driver.snapshot().state);
    check(driver.snapshot().playback == "paused", "connect: the snapshot under the chip still says paused for a page that loads now",
        driver.snapshot().playback);
    check(driver.catalog(albumRequest) > 0, "connect: a catalog request is taken while the chip shows");
    Biscotti::Connect::CommandRequest localPause, localNext;
    localPause.command = Biscotti::Connect::Command::Pause;
    localNext.command = Biscotti::Connect::Command::Next;
    check(driver.playbackState() == "paused" && driver.command(localPause) && !driver.command(localNext),
        "connect: under the chip the player's own state shows through, and Play and Pause are taken but not the rest", driver.playbackState());
    for (int i = 0; i < 100 && driver.snapshot().state != "paused"; ++i)
        steps(1);
    take();
    check(driver.state() == State::Paused && driver.snapshot().state == "paused" && ap.connections == static_cast<int>(connections) + 1
            && lineCount("the page never left") == 1 && lineCount("on disconnected") == 0 && driver.snapshot().hasTrack,
        "connect: and comes back without a state change, the track still there", driver.snapshot().state);

    // No access point for a minute: then the reconnect screen, and back when it answers.
    apDown = true;
    clock.advance(kShortSessionMs);
    ap.closeConnection();
    for (int i = 0; i < 70 && driver.state() == State::Paused; ++i) {
        clock.advance(1000);
        steps(1);
    }
    check(driver.state() != State::Paused && lineCount("showing the reconnect screen") == 1 && lineCount("paused to connecting on disconnected") == 1,
        "connect: no access point for 60 s shows the reconnect screen", stateName(driver.state()));
    apDown = false;
    for (int i = 0; i < 400 && driver.state() != State::Paused; ++i) {
        clock.advance(500);
        steps(1);
    }
    check(driver.state() == State::Paused && driver.snapshot().state == "paused", "connect: and goes back to the track once one answers",
        stateName(driver.state()));

    // login5 refuses: the access point signs in again once, then the second refusal pairs again.
    size_t logins = ap.logins.size();
    spotify.login = FakeSpotify::Login::Refused;
    spotify.expireTokens();
    Biscotti::Connect::CommandRequest next;
    next.command = Biscotti::Connect::Command::Next;
    driver.command(next);
    for (int i = 0; i < 200 && driver.state() != State::Pairing; ++i)
        steps(1);
    check(ap.logins.size() == logins + 1, "connect: a login5 refusal signs in on the access point again once", std::to_string(ap.logins.size() - logins));
    check(driver.state() == State::Pairing && !storage.exists(kCredentialFile) && !driver.snapshot().error.empty(),
        "connect: a second refusal forgets the credential and pairs again", stateName(driver.state()));

    // The phone's log out: like Forget, with a line on the pairing screen, and only the login store goes.
    driver.stopNetwork();
    spotify.login = FakeSpotify::Login::Ok;
    CredentialStore(storage, true).save(stored);
    driver.startNetwork();
    for (int i = 0; i < 400 && driver.state() != State::Idle; ++i) {
        clock.advance(100);
        steps(1);
    }
    check(driver.state() == State::Idle && storage.exists(kCredentialFile), "logout: signed in again from the stored credential", stateName(driver.state()));
    size_t before = allLines.size();
    tls.link().sendText("{\"type\":\"message\",\"uri\":\"hm://connect-state/v1/connect/logout\",\"headers\":{},\"payloads\":[]}");
    for (int i = 0; i < 5 && driver.state() != State::Pairing; ++i)
        steps(1);
    std::string pairingText = driver.snapshot().pairingText;
    check(driver.state() == State::Pairing && !storage.exists(kCredentialFile) && storage.exists(kDeviceIdFile)
            && pairingText.rfind("Signed out from your phone.", 0) == 0,
        "logout: the phone's log out forgets the login and shows the pairing screen with a line", pairingText);
    std::vector<std::string> logoutLines(allLines.begin() + static_cast<long>(before), allLines.end());
    check(logged(logoutLines, "connect: a logout message, signing out") && logged(logoutLines, "driver: forgetting the account, the phone signed it out"),
        "logout: logged");
    driver.stopNetwork();
}

// The pairing code through the driver: the page starts it while pairing, the snapshot and an event
// show the code, the token signs in as auth type 3 with no user name, and the welcome clears it.
void testDriverPairCode()
{
    const std::string token = "BQdrivertokenSECRET0123456789";
    const std::string deviceCode = "ZGV2aWNlLWNvZGUtc2VjcmV0";
    const std::string authorize = "{\"device_code\":\"" + deviceCode + "\",\"user_code\":\"PAIRME\",\"verification_uri\":"
        "\"https://spotify.com/pair\",\"verification_uri_complete\":\"https://spotify.com/pair?code=PAIRME\",\"expires_in\":600,\"interval\":5}";
    Biscotti::Connect::CommandRequest start;
    start.command = Biscotti::Connect::Command::PairWithCode;
    start.flag = true;
    Biscotti::Connect::CommandRequest stop = start;
    stop.flag = false;
    auto pairCodeEvents = [](DriverRig& rig) {
        std::vector<std::string> found;
        for (auto& event : rig.driver->takeEvents())
            if (event.type == "pairingCode")
                found.push_back(event.json);
        return found;
    };
    FakeStorage storage;
    DriverRig rig(storage);
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorize);
    rig.http.answer(kDeviceTokenUrl, 400, "{\"error\":\"authorization_pending\"}");
    rig.ap.accepted.push_back(std::vector<uint8_t>(token.begin(), token.end()));
    rig.driver->startNetwork();
    rig.driver->takeEvents();
    check(rig.driver->command(start), "pair code: accepted while pairing");
    rig.steps(1);
    auto code = rig.driver->snapshot().pairingCode;
    check(code.code == "PAIRME" && code.url == "https://spotify.com/pair" && code.link == "https://spotify.com/pair?code=PAIRME"
            && code.expiresInMs == 600000 && code.status == "waiting",
        "pair code: the snapshot has the code, the url, the link and the time left", code.code + " " + code.status);
    auto events = pairCodeEvents(rig);
    check(events.size() == 1 && events[0].find("\"code\":\"PAIRME\"") != std::string::npos, "pair code: a pairingCode event with it");
    rig.clock.advance(5000);
    rig.steps(3);
    check(pairCodeEvents(rig).empty() && rig.driver->snapshot().pairingCode.expiresInMs == 600000,
        "pair code: the time left doesn't go out every step");
    rig.clock.advance(5000);
    rig.steps(1);
    events = pairCodeEvents(rig);
    check(events.size() == 1 && rig.driver->snapshot().pairingCode.expiresInMs == 590000, "pair code: the time left goes out every 10 s");
    check(rig.ap.logins.empty() && rig.driver->state() == State::Pairing, "pair code: nothing signs in while pending");

    rig.http.answer(kDeviceTokenUrl, 200, "{\"access_token\":\"" + token + "\",\"token_type\":\"Bearer\",\"expires_in\":3600}");
    rig.clock.advance(5000);
    rig.steps(4);
    check(rig.ap.logins.size() == 1 && rig.ap.logins[0].authType == kAuthTypeSpotifyToken && rig.ap.logins[0].userName.empty()
            && rig.ap.logins[0].authData == std::vector<uint8_t>(token.begin(), token.end()),
        "pair code: the token goes to the access point as auth type 3 with no user name");
    check(rig.driver->state() == State::Idle, "pair code: signed in, idle", stateName(rig.driver->state()));
    code = rig.driver->snapshot().pairingCode;
    check(code.code.empty() && code.status.empty() && rig.driver->deviceCode()->status() == DeviceCode::Status::Idle,
        "pair code: cleared and stopped on the welcome");
    events = pairCodeEvents(rig);
    check(!events.empty() && events.back() == "{\"pairingCode\":null}", "pair code: the page hears it cleared", events.empty() ? "" : events.back());
    check(logged(rig.lines, "driver: signed in with the pairing code"), "pair code: logged");
    std::string file;
    LoginMaterial stored;
    check(storage.read(kCredentialFile, file) && decodeCredential(file, stored) && stored.authData == rig.ap.reusable && stored.authType == 1,
        "pair code: the welcome's reusable credential is stored, not the token");
    check(!rig.driver->command(start), "pair code: refused once signed in");
    std::string found;
    for (auto& line : rig.lines)
        for (auto& secret : { token, deviceCode, std::string("PAIRME") })
            if (line.find(secret) != std::string::npos)
                found = line;
    check(found.empty(), "pair code: no code, device code or token in the driver's log", found);

    // Stopped by the page, and by forget.
    FakeStorage other;
    DriverRig stopped(other);
    stopped.http.answer(kDeviceAuthorizeUrl, 200, authorize);
    stopped.driver->startNetwork();
    stopped.driver->command(start);
    stopped.steps(1);
    check(stopped.driver->command(stop), "pair code: stop accepted");
    stopped.steps(1);
    check(stopped.driver->snapshot().pairingCode.code.empty() && logged(stopped.lines, "pairing code: stopped, the page stopped it"),
        "pair code: the page's stop clears it");
    stopped.driver->command(start);
    stopped.steps(1);
    Biscotti::Connect::CommandRequest forget;
    forget.command = Biscotti::Connect::Command::ForgetAccount;
    stopped.driver->command(forget);
    stopped.steps(1);
    check(stopped.driver->snapshot().pairingCode.code.empty() && logged(stopped.lines, "pairing code: stopped, the account was forgotten"),
        "pair code: forget clears it");

    // A refused authorize shows the error status until the page starts again.
    FakeStorage refused;
    DriverRig failing(refused);
    failing.http.answer(kDeviceAuthorizeUrl, 400, "{\"error\":\"invalid_client\"}");
    failing.driver->startNetwork();
    failing.driver->command(start);
    failing.steps(1);
    check(failing.driver->snapshot().pairingCode.status == "error" && logged(failing.lines, "pairing code: error"),
        "pair code: a refused authorize shows error");

    FakeStorage off;
    DriverRig disabled(off, true, false);
    disabled.driver->startNetwork();
    check(!disabled.driver->command(start), "pair code: CONNECT_PAIR_CODE=0 refuses the command");
}

void testLogsCarryNoSecrets()
{
    auto& v = zeroconfVectors["pair"];
    std::vector<std::string> secrets = { "testuser", "canonical-user", v["auth_data"], toHex(std::vector<uint8_t>(8, 0x5c)),
        toHex(std::vector<uint8_t>(8, 0xa7)), std::string(8, '\x5c'), std::string(8, static_cast<char>(0xa7)) };
    secrets.push_back(v["auth_data"].substr(0, 16));
    std::string found;
    for (auto& line : allLines)
        for (auto& secret : secrets)
            if (line.find(secret) != std::string::npos)
                found = line;
    check(allLines.size() > 100 && found.empty(), "logs: no credential, blob or user name in any line", found);
}

} // namespace


// An HTTP client that holds the spclient calls it is armed for until the test lets them go or the
// time runs out, on the thread that made them.
class GatedHttp : public HttpClient {
public:
    explicit GatedHttp(HttpClient& inner)
        : m_inner(inner)
    {
    }

    void arm(int holdMs)
    {
        std::lock_guard<std::mutex> locker(m_lock);
        m_holdMs = holdMs;
        m_released = false;
        m_entered = false;
    }
    void release()
    {
        std::lock_guard<std::mutex> locker(m_lock);
        m_released = true;
        m_wake.notify_all();
    }
    bool entered() const { return m_entered; }

    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        if (request.url.rfind("https://spclient.test", 0) == 0) {
            std::unique_lock<std::mutex> locker(m_lock);
            if (m_holdMs > 0) {
                m_entered = true;
                m_wake.wait_for(locker, std::chrono::milliseconds(m_holdMs), [this] { return m_released; });
            }
        }
        return m_inner.perform(request, response);
    }

private:
    HttpClient& m_inner;
    std::mutex m_lock;
    std::condition_variable m_wake;
    int m_holdMs { 0 };
    bool m_released { false };
    std::atomic<bool> m_entered { false };
};

// A pause on the network thread while a search is out. With the catalog row the search waits on its
// own thread and the pause goes through at once; with CONNECT_CATALOG_THREAD=0 the pause waits
// behind it. The row's thread is a real one here, the rest runs as the other driver tests do.
void testCatalogThread(bool onRow)
{
    std::string label = onRow ? "catalog thread: " : "catalog inline: ";
    auto& v = zeroconfVectors["pair"];
    FakeStorage storage;
    FakeClock clock;
    FakeRandom random;
    FakeSpotify spotify(clock);
    FakeSpotify catalogSpotify(clock);
    GatedHttp mainHttp(spotify);
    GatedHttp rowHttp(catalogSpotify);
    FakeDealerConnector tls(clock);
    FakePlayer player(clock);
    FakeUdpSocket udp;
    FakeTcpListener listener;
    FakeExecutor executor;
    FakeAp ap(clock, apVectors["rsa"]);
    FakeTcpConnector connector([&](const std::string&, uint16_t) -> std::unique_ptr<TcpStream> { return ap.connect(); });
    ap.accepted.push_back(ap.reusable);
    for (auto* fake : { &spotify, &catalogSpotify }) {
        fake->userName = ap.canonicalName;
        fake->credential = ap.reusable;
        fake->deviceId = v["device_id"];
    }
    storage.write(kDeviceIdFile, v["device_id"] + "\n");
    SessionDriver::Options options;
    options.pairing.deviceName = "Nintendo Wii U";
    options.pairing.address = "192.0.2.10";
    options.pairing.privateKey = fromHex(v["device_private"]);
    options.session.serverModulus = ap.modulus();
    options.softwareVersion = "test";
    options.catalogThread = onRow;
    options.offThreadWaitMs = 1500;
    SessionDriver::Parts parts { udp, listener, connector, mainHttp, clock, random, storage };
    parts.tls = &tls;
    parts.player = &player;
    parts.executor = &executor;
    parts.catalogHttp = &rowHttp;
    std::mutex logLock;
    std::vector<std::string> lines;
    auto logged = [&](const char* text) {
        std::lock_guard<std::mutex> locker(logLock);
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(text) != std::string::npos; });
    };
    SessionDriver driver(parts, options, [&](const std::string& line) {
        std::lock_guard<std::mutex> locker(logLock);
        lines.push_back(line);
    });
    auto steps = [&](int count) {
        for (int i = 0; i < count; ++i) {
            driver.stepNetwork(50);
            executor.run(Row::ApSignIn);
        }
    };
    LoginMaterial stored;
    stored.userName = ap.canonicalName;
    stored.authType = 1;
    stored.authData = ap.reusable;
    CredentialStore(storage, true).save(stored);
    driver.startNetwork();
    for (int i = 0; i < 200 && driver.state() != State::Idle; ++i) {
        clock.advance(100);
        steps(1);
    }
    check(driver.state() == State::Idle && driver.device(), (label + "idle once the device is on the list").c_str(), stateName(driver.state()));
    check(logged(onRow ? "catalog: on its own thread" : "catalog: on the network thread, CONNECT_CATALOG_THREAD=0"), (label + "the log says where the catalog runs").c_str());

    std::vector<std::string> list = { fakeTrackUri(1), fakeTrackUri(2) };
    ProtoWriter current;
    current.string(1, list[0]);
    ProtoWriter playback;
    playback.varint(1, clock.unixMs());
    playback.message(5, current);
    ProtoWriter page;
    for (auto& uri : list) {
        ProtoWriter track;
        track.string(1, uri);
        page.message(4, track);
    }
    ProtoWriter context;
    context.string(1, "spotify:album:0000000000000000000001");
    context.message(5, page);
    ProtoWriter session;
    session.message(2, context);
    ProtoWriter transfer;
    transfer.message(2, playback);
    transfer.message(3, session);
    tls.link().sendText("{\"type\":\"request\",\"key\":\"t1\",\"message_ident\":\"hm://connect-state/v1/player/command\",\"payload\":"
        "{\"message_id\":1,\"sent_by_device_id\":\"phone-1\",\"command\":{\"endpoint\":\"transfer\",\"data\":\""
        + base64Encode(transfer.data().data(), transfer.data().size()) + "\"}}}");
    steps(10);
    check(driver.state() == State::Playing, (label + "a transfer plays").c_str(), stateName(driver.state()));
    driver.takeEvents();

    auto catalogEvents = [&] {
        std::vector<JsonValue> found;
        for (auto& event : driver.takeEvents()) {
            JsonValue value;
            if (event.type == "catalog" && parseJson(event.json, value))
                found.push_back(value);
        }
        return found;
    };
    Biscotti::Connect::CatalogRequest search;
    search.kind = "album";
    search.uri = "spotify:album:0000000000000000000001";
    GatedHttp& slow = onRow ? rowHttp : mainHttp;
    slow.arm(onRow ? 3000 : 300);
    uint32_t first = driver.catalog(search);
    uint32_t second = driver.catalog(search);
    Biscotti::Connect::CommandRequest pause;
    pause.command = Biscotti::Connect::Command::Pause;
    check(first > 0 && second > first && driver.command(pause), (label + "a search, another, and a pause are taken").c_str());

    std::thread rowThread;
    auto started = std::chrono::steady_clock::now();
    auto sinceMs = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count(); };
    if (onRow) {
        driver.stepNetwork(50);
        executor.run(Row::ApSignIn);
        check(executor.pending(Row::Catalog) == 1, (label + "the search is handed to the catalog row").c_str());
        rowThread = std::thread([&] { executor.run(Row::Catalog); });
        for (int i = 0; i < 2000 && !rowHttp.entered(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(rowHttp.entered(), (label + "the search is out on the row's thread").c_str());
        started = std::chrono::steady_clock::now();
        steps(10);
    } else
        steps(10);
    auto took = sinceMs();
    bool paused = driver.state() == State::Paused && !spotify.puts.empty() && spotify.puts.back().paused;
    if (onRow) {
        check(paused && took < 800, (label + "the pause goes through while the search is out").c_str(), std::to_string(took) + " ms");
        check(catalogEvents().empty() && executor.pending(Row::Catalog) == 0, (label + "the search hasn't answered, and the next waits its turn").c_str());
        rowHttp.release();
        rowThread.join();
        steps(1);
        check(executor.pending(Row::Catalog) == 1, (label + "the next search is handed over once the first ends").c_str());
        executor.run(Row::Catalog);
        auto answers = catalogEvents();
        check(answers.size() == 2 && answers[0]["id"].integer() == first && answers[1]["id"].integer() == second
                && answers[0]["kind"].string() == "album" && answers[0].has("ok"),
            (label + "both answers come back as catalog events in order").c_str(), std::to_string(answers.size()));
        check(catalogSpotify.tokensIssued >= 1 && catalogSpotify.metadataCalls >= 1,
            (label + "the row used its own client and token").c_str(), std::to_string(catalogSpotify.tokensIssued));
    } else {
        check(paused && took >= 250, (label + "with the search inline the pause waits for it").c_str(), std::to_string(took) + " ms");
        auto answers = catalogEvents();
        check(!answers.empty() && answers[0]["id"].integer() == first, (label + "and the answer comes back").c_str());
    }

    if (onRow) {
        // A stop while a search is out waits for it, then ends clean.
        slow.arm(600);
        driver.catalog(search);
        driver.stepNetwork(50);
        rowThread = std::thread([&] { executor.run(Row::Catalog); });
        for (int i = 0; i < 2000 && !rowHttp.entered(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        started = std::chrono::steady_clock::now();
        driver.stopNetwork();
        auto stopMs = sinceMs();
        rowThread.join();
        check(stopMs < 3000 && logged("the requests on other threads ended"), (label + "a stop waits for the search that is out").c_str(), std::to_string(stopMs) + " ms");

        // A stop that gives up on a search the row hasn't run leaves the job what it uses.
        driver.startNetwork();
        for (int i = 0; i < 200 && driver.state() != State::Idle; ++i) {
            clock.advance(100);
            steps(1);
        }
        driver.takeEvents();
        driver.catalog(search);
        driver.stepNetwork(50);
        check(executor.pending(Row::Catalog) == 1, (label + "a search waits on the row").c_str());
        driver.stopNetwork();
        check(logged("going on without it"), (label + "the stop gave up on it").c_str());
        executor.run(Row::Catalog);
        check(catalogEvents().size() == 1, (label + "the search ran after the stop and its answer still comes back").c_str());

        // A Forget while a search waits on the row: the old account's answer becomes an error.
        driver.startNetwork();
        auto ready = [&] { return driver.device() && driver.device()->status() == ConnectDevice::Status::Ready; };
        for (int i = 0; i < 200 && !ready(); ++i) {
            clock.advance(100);
            steps(1);
        }
        driver.takeEvents();
        // One search has answered but the page hasn't taken it, the other waits on the row.
        uint32_t done = driver.catalog(search);
        driver.stepNetwork(50);
        executor.run(Row::Catalog);
        uint32_t asked = driver.catalog(search);
        driver.stepNetwork(50);
        check(executor.pending(Row::Catalog) == 1, (label + "a search waits on the row before the Forget").c_str());
        Biscotti::Connect::CommandRequest forget;
        forget.command = Biscotti::Connect::Command::ForgetAccount;
        driver.command(forget);
        driver.stepNetwork(50);
        check(logged("catalog: emptied for the next account"), (label + "the Forget empties the catalog").c_str());
        executor.run(Row::Catalog);
        driver.stepNetwork(50);
        auto answers = catalogEvents();
        check(answers.size() == 2 && answers[0]["id"].integer() == done && !answers[0]["ok"].boolean()
                && answers[0]["error"].string() == "Not connected to Spotify",
            (label + "an answer from before the Forget that wasn't taken yet answers not connected").c_str(), std::to_string(answers.size()));
        check(answers.size() == 2 && answers[1]["id"].integer() == asked && !answers[1]["ok"].boolean()
                && answers[1]["error"].string() == "Not connected to Spotify",
            (label + "the search from before the Forget answers not connected, not with the old account's answer").c_str(), answers.size() < 2 ? "" : answers[1]["error"].string());
        driver.stopNetwork();
    } else
        driver.stopNetwork();
}

// The pairing code's requests go to the sign-in row when there is one, and the driver leaves the
// code alone until the request ends.
void testPairCodeOffThread()
{
    const std::string authorize = "{\"device_code\":\"ZGV2aWNlLWNvZGUtc2VjcmV0\",\"user_code\":\"PAIRME\",\"verification_uri\":"
        "\"https://spotify.com/pair\",\"verification_uri_complete\":\"https://spotify.com/pair?code=PAIRME\",\"expires_in\":600,\"interval\":5}";
    Biscotti::Connect::CommandRequest start;
    start.command = Biscotti::Connect::Command::PairWithCode;
    start.flag = true;
    FakeStorage storage;
    DriverRig rig(storage, true, true, false, true);
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorize);
    rig.http.answer(kDeviceTokenUrl, 400, "{\"error\":\"authorization_pending\"}");
    rig.driver->startNetwork();
    rig.driver->takeEvents();
    check(rig.driver->command(start), "pair code on the row: accepted");
    rig.driver->stepNetwork(50);
    check(rig.executor.pending(Row::ApSignIn) == 1 && rig.driver->snapshot().pairingCode.code.empty()
            && !logged(rig.lines, "pairing code: authorize"),
        "pair code on the row: the authorize waits for the sign-in thread");
    rig.driver->stepNetwork(50);
    check(rig.executor.pending(Row::ApSignIn) == 1, "pair code on the row: and the driver leaves it alone meanwhile");
    rig.executor.run(Row::ApSignIn);
    rig.driver->stepNetwork(50);
    check(rig.driver->snapshot().pairingCode.code == "PAIRME" && logged(rig.lines, "pairing code: waiting"),
        "pair code on the row: the code shows once the request ended");
    rig.clock.advance(5000);
    rig.driver->stepNetwork(50);
    check(rig.executor.pending(Row::ApSignIn) == 1, "pair code on the row: a poll goes to the row too");
    rig.executor.run(Row::ApSignIn);
    rig.driver->stepNetwork(50);
    check(rig.driver->snapshot().pairingCode.code == "PAIRME", "pair code on the row: and the code stays");

    rig.clock.advance(5000);
    rig.driver->stepNetwork(50);
    check(rig.executor.pending(Row::ApSignIn) == 1, "pair code on the row: another poll waits on the row");
    size_t asked = rig.http.requests().size();
    rig.driver.reset();
    check(logged(rig.lines, "going on without it"), "pair code on the row: the driver's end gave up on the poll");
    rig.executor.run(Row::ApSignIn);
    check(rig.http.requests().size() == asked + 1, "pair code on the row: the poll ran after the driver was gone");

    // A Forget while a poll is out drops the token that poll brings back.
    FakeStorage forgotten;
    DriverRig late(forgotten, true, true, false, true);
    late.http.answer(kDeviceAuthorizeUrl, 200, authorize);
    late.http.answer(kDeviceTokenUrl, 400, "{\"error\":\"authorization_pending\"}");
    late.driver->startNetwork();
    late.driver->command(start);
    late.driver->stepNetwork(50);
    late.executor.run(Row::ApSignIn);
    late.driver->stepNetwork(50);
    late.clock.advance(5000);
    late.driver->stepNetwork(50);
    check(late.executor.pending(Row::ApSignIn) == 1, "pair code on the row: a poll is out before the Forget");
    late.http.answer(kDeviceTokenUrl, 200, "{\"access_token\":\"made-up-token\",\"token_type\":\"Bearer\",\"expires_in\":3600}");
    Biscotti::Connect::CommandRequest forget;
    forget.command = Biscotti::Connect::Command::ForgetAccount;
    bool forgot = false;
    late.http.during = [&](const HttpClientRequest&) {
        if (forgot)
            return;
        forgot = true;
        late.driver->command(forget);
        late.driver->stepNetwork(50);
    };
    late.executor.run(Row::ApSignIn);
    check(logged(late.lines, "forgetting the account"), "pair code on the row: the Forget ran while the poll was out");
    for (int i = 0; i < 5; ++i)
        late.driver->stepNetwork(50);
    check(late.ap.logins.empty() && !logged(late.lines, "the pairing code was approved"),
        "pair code on the row: the poll's token from before the Forget never signs in");
    check(late.driver->snapshot().pairingCode.code.empty(), "pair code on the row: and no code shows after the Forget");
}

int main()
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    apVectors = loadVectors("test/vectors/ap.txt");
    zeroconfVectors = loadVectors();
    check(apVectors.count("rsa") && zeroconfVectors.count("pair"), "vectors loaded");
    testWelcome(4096);
    testWelcome(1);
    testShortSession();
    testKeepalive();
    testTyped();
    testRefusals();
    testFailures();
    testApresolveFallback();
    testDriver();
    testDriverConnect();
    testDriverPairCode();
    testOffThread();
    testOffThreadHang();
    testDriverOffThread();
    testPairCodeOffThread();
    testCatalogThread(true);
    testCatalogThread(false);
    testLogsCarryNoSecrets();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
