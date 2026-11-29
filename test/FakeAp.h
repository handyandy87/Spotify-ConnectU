// The server side of an access point, for the session tests: it reads the ClientHello, answers
// with a signed DH value, checks the challenge answer, decrypts the Login and answers it, then
// pings and sends what the test asks. It signs with the throwaway key in vectors/ap.txt, so the
// session under test gets that key's modulus in place of the service's.
//
// A FakeApStream is the client's end of one connection. A read with nothing waiting moves the fake
// clock on by the read's timeout, so a server that hangs runs the session's timeouts out at once.
//
// connect() can be slow (it moves the fake clock on first) or hang until the test lets it go, for
// the session's attempts on a thread of their own.

#pragma once

#include "ApProtocol.h"
#include "DiffieHellman.h"
#include "Net.h"
#include "Protobuf.h"
#include "Sha1.h"
#include "Shannon.h"
#include "fake/FakeClock.h"
#include "vectors.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace App {

class FakeAp {
public:
    enum class Mode {
        Normal,
        // login_failed in place of the challenge.
        RefuseAtHello,
        // An upgrade message in place of the challenge.
        Upgrade,
        // Reads the hello and says nothing.
        HangAfterHello,
        // A signature over something else.
        BadSignature,
        // A challenge answer it takes as wrong, answered in plaintext.
        RefuseChallenge,
        // Reads the login and says nothing.
        HangAfterLogin,
        // Random bytes in place of the answer to the login.
        GarbageAfterLogin,
        // Reads the login and closes the connection.
        DropDuringLogin,
    };

    struct Login {
        std::string userName;
        uint32_t authType { 0 };
        std::vector<uint8_t> authData;
        std::string deviceId;
        std::string versionString;
        uint64_t cpu { 99 };
        uint64_t os { 99 };
    };

    FakeAp(FakeClock& clock, const std::map<std::string, std::string>& rsa)
        : m_clock(clock)
        , m_n(fromHex(rsa.at("n")))
        , m_d(fromHex(rsa.at("d")))
    {
        uint8_t key[95];
        for (size_t i = 0; i < sizeof(key); ++i)
            key[i] = static_cast<uint8_t>(i * 13 + 7);
        m_dh.setPrivateKey(key, sizeof(key));
    }

    // What it does with the next connections.
    Mode mode { Mode::Normal };
    // The code for RefuseAtHello, and for a login whose auth data isn't accepted.
    uint32_t failCode { ApError::BadCredentials };
    // The retry delay in seconds that refusal carries, none when 0.
    uint32_t failDelay { 0 };
    // Auth data it takes, and the user name and reusable credential it answers with.
    std::vector<std::vector<uint8_t>> accepted;
    std::string canonicalName { "canonical-user" };
    std::vector<uint8_t> reusable { std::vector<uint8_t>(96, 0x5c) };
    // After the welcome: a country code, product info and a first ping.
    bool sendExtras { true };
    bool ackPongs { true };
    // The most a read hands back; 1 makes the session take everything a byte at a time.
    size_t readChunk { 4096 };
    // A slow connect: connect() moves the fake clock on by this much first.
    uint32_t connectDelayMs { 0 };

    // What it saw.
    std::vector<Login> logins;
    std::vector<std::vector<uint8_t>> pongs;
    uint64_t platform { 0 };
    uint64_t version { 0 };
    int connections { 0 };

    class Stream : public TcpStream {
    public:
        Stream(FakeAp& ap)
            : m_ap(ap)
        {
        }
        int read(uint8_t* buffer, size_t capacity, uint32_t timeoutMs) override
        {
            if (m_ap.m_toClient.empty()) {
                if (m_ap.m_closed || m_closed)
                    return -1;
                m_ap.m_clock.advance(timeoutMs);
                return 0;
            }
            size_t size = std::min({ capacity, m_ap.readChunk, m_ap.m_toClient.size() });
            for (size_t i = 0; i < size; ++i) {
                buffer[i] = m_ap.m_toClient.front();
                m_ap.m_toClient.pop_front();
            }
            return static_cast<int>(size);
        }
        bool write(const uint8_t* data, size_t size) override
        {
            if (m_closed || m_ap.m_closed)
                return false;
            m_ap.fromClient(data, size);
            return true;
        }
        Endpoint peer() const override { return { "203.0.113.4", 443 }; }
        void close() override { m_closed = true; }

    private:
        FakeAp& m_ap;
        bool m_closed { false };
    };

    // A hanging connect: from hold() on, connect() waits for release(), from any thread.
    void hold()
    {
        std::lock_guard<std::mutex> locker(m_holdLock);
        m_held = true;
    }
    void release()
    {
        std::lock_guard<std::mutex> locker(m_holdLock);
        m_held = false;
        m_holdChanged.notify_all();
    }
    // Whether a connect() is waiting in a hold.
    bool holding()
    {
        std::lock_guard<std::mutex> locker(m_holdLock);
        return m_holding;
    }

    // A new connection: the old one's state goes.
    std::unique_ptr<TcpStream> connect()
    {
        {
            std::unique_lock<std::mutex> locker(m_holdLock);
            m_holding = m_held;
            m_holdChanged.wait(locker, [this] { return !m_held; });
            m_holding = false;
        }
        if (connectDelayMs)
            m_clock.advance(connectDelayMs);
        ++connections;
        m_phase = Phase::Hello;
        m_in.clear();
        m_toClient.clear();
        m_acc.clear();
        m_closed = false;
        return std::make_unique<Stream>(*this);
    }

    // A packet from the server, once signed in.
    void send(uint8_t cmd, const std::vector<uint8_t>& payload)
    {
        std::vector<uint8_t> packet;
        m_encoder.encode(cmd, payload.data(), payload.size(), packet);
        m_toClient.insert(m_toClient.end(), packet.begin(), packet.end());
    }
    void ping(uint32_t stamp)
    {
        send(PacketType::Ping, { static_cast<uint8_t>(stamp >> 24), static_cast<uint8_t>(stamp >> 16), static_cast<uint8_t>(stamp >> 8),
                                   static_cast<uint8_t>(stamp) });
    }
    void garbage(size_t size)
    {
        for (size_t i = 0; i < size; ++i)
            m_toClient.push_back(static_cast<uint8_t>(i * 37 + 11));
    }
    void closeConnection() { m_closed = true; }
    bool signedIn() const { return m_phase == Phase::Packets; }

    // gs signed with the test key, as the service signs its own.
    std::vector<uint8_t> sign(const std::vector<uint8_t>& message) const
    {
        static const uint8_t info[] = { 0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14 };
        std::vector<uint8_t> block(m_n.size(), 0xff);
        block[0] = 0x00;
        block[1] = 0x01;
        size_t at = block.size() - sizeof(info) - 20;
        block[at - 1] = 0x00;
        std::copy(std::begin(info), std::end(info), block.begin() + static_cast<std::ptrdiff_t>(at));
        auto digest = Sha1::digest(message.data(), message.size());
        std::copy(digest.begin(), digest.end(), block.begin() + static_cast<std::ptrdiff_t>(at + sizeof(info)));
        std::vector<uint8_t> signature;
        modExp(block.data(), block.size(), m_d.data(), m_d.size(), m_n.data(), m_n.size(), signature);
        signature.insert(signature.begin(), m_n.size() - signature.size(), 0);
        return signature;
    }

    const std::vector<uint8_t>& modulus() const { return m_n; }

private:
    enum class Phase { Hello, Response, Packets, Done };

    static void be32(std::vector<uint8_t>& out, uint32_t value)
    {
        for (int shift = 24; shift >= 0; shift -= 8)
            out.push_back(static_cast<uint8_t>(value >> shift));
    }
    static uint32_t readBe32(const std::vector<uint8_t>& in, size_t at)
    {
        return uint32_t(in[at]) << 24 | uint32_t(in[at + 1]) << 16 | uint32_t(in[at + 2]) << 8 | in[at + 3];
    }
    void reply(const std::vector<uint8_t>& bytes) { m_toClient.insert(m_toClient.end(), bytes.begin(), bytes.end()); }

    void fromClient(const uint8_t* data, size_t size)
    {
        if (m_phase == Phase::Packets) {
            m_decoder.push(data, size);
            while (true) {
                auto result = m_decoder.take();
                if (result != PacketDecoder::Result::Packet)
                    break;
                packet(m_decoder.cmd(), m_decoder.payload());
            }
            return;
        }
        m_in.insert(m_in.end(), data, data + size);
        if (m_phase == Phase::Hello && m_in.size() >= 6) {
            uint32_t length = readBe32(m_in, 2);
            if (m_in.size() < length)
                return;
            std::vector<uint8_t> hello(m_in.begin(), m_in.begin() + length);
            m_in.erase(m_in.begin(), m_in.begin() + length);
            hello_(hello);
        }
        if (m_phase == Phase::Response && m_in.size() >= 4) {
            uint32_t length = readBe32(m_in, 0);
            if (m_in.size() < length)
                return;
            std::vector<uint8_t> body(m_in.begin() + 4, m_in.begin() + length);
            m_in.erase(m_in.begin(), m_in.begin() + length);
            response(body);
        }
    }

    void hello_(const std::vector<uint8_t>& hello)
    {
        m_acc = hello;
        ProtoField buildInfo, union_, dhHello, gc;
        protoFindBytes(hello.data() + 6, hello.size() - 6, 10, buildInfo);
        protoFindVarint(buildInfo.data, buildInfo.size, 30, platform);
        protoFindVarint(buildInfo.data, buildInfo.size, 40, version);
        protoFindBytes(hello.data() + 6, hello.size() - 6, 50, union_);
        protoFindBytes(union_.data, union_.size, 10, dhHello);
        protoFindBytes(dhHello.data, dhHello.size, 10, gc);
        m_gc.assign(gc.data, gc.data + gc.size);

        ProtoWriter message;
        if (mode == Mode::HangAfterHello) {
            m_phase = Phase::Done;
            return;
        }
        if (mode == Mode::RefuseAtHello) {
            ProtoWriter failed;
            failed.varint(10, failCode);
            message.message(30, failed);
        } else if (mode == Mode::Upgrade) {
            ProtoWriter upgrade;
            upgrade.bytes(10, std::vector<uint8_t>(4, 1));
            message.message(20, upgrade);
        } else {
            const auto& gs = m_dh.publicKey();
            ProtoWriter dh;
            dh.bytes(10, gs);
            dh.varint(20, 0);
            dh.bytes(30, sign(mode == Mode::BadSignature ? std::vector<uint8_t>(gs.begin() + 1, gs.end()) : gs));
            ProtoWriter cryptoChallenge;
            cryptoChallenge.message(10, dh);
            ProtoWriter challenge;
            challenge.message(10, cryptoChallenge);
            challenge.bytes(50, std::vector<uint8_t>(16, 0x42));
            challenge.bytes(60, std::vector<uint8_t>(1, 0x30));
            message.message(10, challenge);
        }
        std::vector<uint8_t> framed;
        be32(framed, static_cast<uint32_t>(4 + message.data().size()));
        framed.insert(framed.end(), message.data().begin(), message.data().end());
        m_acc.insert(m_acc.end(), framed.begin(), framed.end());
        reply(framed);
        m_phase = mode == Mode::Normal || mode == Mode::RefuseChallenge || mode == Mode::HangAfterLogin || mode == Mode::GarbageAfterLogin
                || mode == Mode::DropDuringLogin
            ? Phase::Response
            : Phase::Done;
    }

    void response(const std::vector<uint8_t>& body)
    {
        ProtoField cryptoResponse, dh, hmac, pow, crypto;
        protoFindBytes(body.data(), body.size(), 10, cryptoResponse);
        protoFindBytes(cryptoResponse.data, cryptoResponse.size, 10, dh);
        protoFindBytes(dh.data, dh.size, 10, hmac);
        bool empties = protoFindBytes(body.data(), body.size(), 20, pow) && protoFindBytes(body.data(), body.size(), 30, crypto)
            && !pow.size && !crypto.size;
        std::vector<uint8_t> secret;
        m_dh.sharedSecret(m_gc.data(), m_gc.size(), secret);
        SessionKeys keys;
        deriveSessionKeys(secret, m_acc, keys);
        bool good = empties && hmac.size == 20 && std::equal(keys.challenge.begin(), keys.challenge.end(), hmac.data);
        if (!good || mode == Mode::RefuseChallenge) {
            // 00 00 00 09, field 30 with 2 bytes, field 10 = the code.
            reply({ 0x00, 0x00, 0x00, 0x09, 0xf2, 0x01, 0x02, 0x50, static_cast<uint8_t>(ApError::BadCredentials) });
            m_phase = Phase::Done;
            return;
        }
        // The server's view: it decrypts with the client's send key and encrypts with its receive key.
        m_decoder.key(keys.send.data(), keys.send.size());
        m_encoder.key(keys.receive.data(), keys.receive.size());
        m_phase = Phase::Packets;
    }

    void packet(uint8_t cmd, const std::vector<uint8_t>& payload)
    {
        if (cmd == PacketType::Pong) {
            pongs.push_back(payload);
            if (ackPongs)
                send(PacketType::PongAck, { });
            return;
        }
        if (cmd != PacketType::Login)
            return;
        Login login;
        ProtoField credentials, field, system;
        if (protoFindBytes(payload.data(), payload.size(), 10, credentials)) {
            if (protoFindBytes(credentials.data, credentials.size, 10, field))
                login.userName.assign(reinterpret_cast<const char*>(field.data), field.size);
            uint64_t type = 0;
            protoFindVarint(credentials.data, credentials.size, 20, type);
            login.authType = static_cast<uint32_t>(type);
            if (protoFindBytes(credentials.data, credentials.size, 30, field))
                login.authData.assign(field.data, field.data + field.size);
        }
        if (protoFindBytes(payload.data(), payload.size(), 50, system)) {
            protoFindVarint(system.data, system.size, 10, login.cpu);
            protoFindVarint(system.data, system.size, 60, login.os);
            if (protoFindBytes(system.data, system.size, 100, field))
                login.deviceId.assign(reinterpret_cast<const char*>(field.data), field.size);
        }
        if (protoFindBytes(payload.data(), payload.size(), 70, field))
            login.versionString.assign(reinterpret_cast<const char*>(field.data), field.size);
        logins.push_back(login);

        if (mode == Mode::HangAfterLogin)
            return;
        if (mode == Mode::DropDuringLogin) {
            m_closed = true;
            return;
        }
        if (mode == Mode::GarbageAfterLogin) {
            garbage(70000);
            return;
        }
        bool ok = false;
        for (auto& data : accepted)
            ok |= data == login.authData;
        if (!ok) {
            ProtoWriter failed;
            failed.varint(10, failCode);
            if (failDelay)
                failed.varint(20, failDelay);
            send(PacketType::AuthFailure, failed.data());
            return;
        }
        ProtoWriter welcome;
        welcome.string(10, canonicalName);
        welcome.varint(20, 0);
        welcome.varint(30, 1);
        welcome.bytes(40, reusable);
        send(PacketType::ApWelcome, welcome.data());
        if (sendExtras) {
            send(PacketType::CountryCode, { 'S', 'E' });
            std::string info = "<?xml version=\"1.0\" encoding=\"utf-8\"?><products><product><type>premium</type></product></products>";
            send(PacketType::ProductInfo, std::vector<uint8_t>(info.begin(), info.end()));
            send(PacketType::LicenseVersion, { 0, 7 });
            ping(1);
        }
    }

    FakeClock& m_clock;
    std::vector<uint8_t> m_n;
    std::vector<uint8_t> m_d;
    DiffieHellman m_dh;
    Phase m_phase { Phase::Hello };
    std::vector<uint8_t> m_in;
    std::deque<uint8_t> m_toClient;
    std::vector<uint8_t> m_acc;
    std::vector<uint8_t> m_gc;
    PacketEncoder m_encoder;
    PacketDecoder m_decoder;
    bool m_closed { false };
    std::mutex m_holdLock;
    std::condition_variable m_holdChanged;
    bool m_held { false };
    bool m_holding { false };
};

} // namespace App
