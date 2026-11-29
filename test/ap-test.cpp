// The access point's pieces on their own: Shannon and its framing against test/vectors/ap.txt,
// the protobuf reader, the RSA check, DH and the key derivation, the messages, apresolve and the
// credential file, with negative and fuzz cases for every parser.

#include "ApProtocol.h"
#include "ApResolve.h"
#include "ClientId.h"
#include "CredentialStore.h"
#include "DiffieHellman.h"
#include "Protobuf.h"
#include "Rsa.h"
#include "Shannon.h"
#include "ZeroconfHandler.h"
#include "check.h"
#include "fake/FakeClock.h"
#include "fake/FakeHttpClient.h"
#include "fake/FakeRandom.h"
#include "fake/FakeStorage.h"
#include "vectors.h"

#include <algorithm>
#include <cstring>

using namespace App;

namespace {

std::vector<uint8_t> counting(size_t size, uint8_t first)
{
    std::vector<uint8_t> out;
    for (size_t i = 0; i < size; ++i)
        out.push_back(static_cast<uint8_t>(first + i));
    return out;
}

std::vector<uint8_t> bytesOf(const std::string& text)
{
    return std::vector<uint8_t>(text.begin(), text.end());
}

// A packet as the vectors give it: the encoder's output at a given counter.
std::vector<uint8_t> encodeAt(const std::vector<uint8_t>& key, uint32_t counter, uint8_t cmd, const std::vector<uint8_t>& payload)
{
    PacketEncoder encoder;
    encoder.key(key.data(), key.size());
    std::vector<uint8_t> out;
    for (uint32_t i = 0; i < counter; ++i)
        encoder.encode(0, nullptr, 0, out);
    out.clear();
    encoder.encode(cmd, payload.data(), payload.size(), out);
    return out;
}

void testShannon(VectorSection& v)
{
    auto k20 = counting(20, 1);
    auto k32 = counting(32, 0);
    Shannon cipher;
    cipher.key(k20.data(), k20.size());
    cipher.nonce(0);
    uint8_t zero[8] = { };
    cipher.encrypt(zero, sizeof(zero));
    uint8_t mac[4];
    cipher.finish(mac, sizeof(mac));
    check(toHex(std::vector<uint8_t>(zero, zero + 8)) == v["k20_n0_zero8"], "shannon: keystream over zeros");
    check(toHex(std::vector<uint8_t>(mac, mac + 4)) == v["k20_n0_zero8_mac"], "shannon: MAC over zeros");

    check(toHex(encodeAt(k32, 0, 0xab, bytesOf("hello"))) == v["k32_c0_ab_hello"], "packet: counter 0, hello");
    check(toHex(encodeAt(k32, 1, 0x49, std::vector<uint8_t>({ 0, 0, 0, 0x2a }))) == v["k32_c1_49_ping"], "packet: counter 1, ping");
    check(toHex(encodeAt(k32, 5, 0x04, { })) == v["k32_c5_04_empty"], "packet: counter 5, empty");

    // The encoder can't jump far ahead, so the high counters go through Shannon by hand.
    auto byHand = [&](uint32_t counter, uint8_t cmd, const std::vector<uint8_t>& payload) {
        Shannon s;
        s.key(k32.data(), k32.size());
        s.nonce(counter);
        std::vector<uint8_t> buffer = { cmd, static_cast<uint8_t>(payload.size() >> 8), static_cast<uint8_t>(payload.size()) };
        buffer.insert(buffer.end(), payload.begin(), payload.end());
        s.encrypt(buffer.data(), buffer.size());
        uint8_t tag[4];
        s.finish(tag, 4);
        buffer.insert(buffer.end(), tag, tag + 4);
        return buffer;
    };
    std::vector<uint8_t> p37, p300;
    for (int i = 0; i < 37; ++i)
        p37.push_back(static_cast<uint8_t>(i * 7 + 3));
    for (int i = 0; i < 300; ++i)
        p300.push_back(static_cast<uint8_t>(i ^ 0x5a));
    check(toHex(byHand(0x01020304, 0x1b, p37)) == v["k32_c01020304_1b_p37"], "packet: counter 0x01020304, 37 bytes");
    check(toHex(byHand(0xffffffffu, 0x50, p300)) == v["k32_cffffffff_50_p300"], "packet: counter 0xffffffff, 300 bytes");
    check(byHand(0, 0xab, bytesOf("hello")) == fromHex(v["k32_c0_ab_hello"]), "packet: by hand matches the encoder");

    // Decrypting gives back what went in.
    Shannon a, b;
    a.key(k32.data(), k32.size());
    b.key(k32.data(), k32.size());
    a.nonce(7);
    b.nonce(7);
    auto text = p300;
    a.encrypt(text.data(), text.size());
    check(text != p300, "shannon: ciphertext differs");
    b.decrypt(text.data(), text.size());
    uint8_t macA[4], macB[4];
    a.finish(macA, 4);
    b.finish(macB, 4);
    check(text == p300 && !memcmp(macA, macB, 4), "shannon: decrypt round trip, same MAC");
}

void testFraming(VectorSection& v)
{
    auto k32 = counting(32, 0);
    PacketDecoder decoder;
    decoder.key(k32.data(), k32.size());
    auto hello = fromHex(v["k32_c0_ab_hello"]);
    auto ping = fromHex(v["k32_c1_49_ping"]);
    std::vector<uint8_t> both = hello;
    both.insert(both.end(), ping.begin(), ping.end());
    decoder.push(both.data(), both.size());
    check(decoder.take() == PacketDecoder::Result::Packet && decoder.cmd() == 0xab && decoder.payload() == bytesOf("hello"),
        "framing: first of two packets in one push");
    check(decoder.take() == PacketDecoder::Result::Packet && decoder.cmd() == 0x49 && decoder.payload() == std::vector<uint8_t>({ 0, 0, 0, 0x2a }),
        "framing: second packet");
    check(decoder.take() == PacketDecoder::Result::NeedMore && decoder.pending() == 0, "framing: then nothing");

    // One byte at a time.
    PacketDecoder slow;
    slow.key(k32.data(), k32.size());
    int packets = 0;
    bool wrong = false;
    for (uint8_t byte : both) {
        slow.push(&byte, 1);
        auto result = slow.take();
        if (result == PacketDecoder::Result::Packet)
            ++packets;
        else if (result == PacketDecoder::Result::BadMac)
            wrong = true;
    }
    check(packets == 2 && !wrong, "framing: one-byte pushes give both packets");

    // A flipped bit anywhere fails the MAC, and the decoder stays broken.
    int caught = 0;
    for (size_t bit = 0; bit < hello.size() * 8; ++bit) {
        auto bad = hello;
        bad[bit / 8] ^= static_cast<uint8_t>(1 << (bit % 8));
        PacketDecoder d;
        d.key(k32.data(), k32.size());
        d.push(bad.data(), bad.size());
        auto result = d.take();
        // A flip in the length bytes can make it wait for more instead.
        if (result == PacketDecoder::Result::BadMac || (bit >= 8 && bit < 24 && result == PacketDecoder::Result::NeedMore))
            ++caught;
    }
    check(caught == static_cast<int>(hello.size() * 8), "framing: every flipped bit is caught");
    PacketDecoder broken;
    broken.key(k32.data(), k32.size());
    auto bad = hello;
    bad.back() ^= 1;
    broken.push(bad.data(), bad.size());
    broken.take();
    broken.push(ping.data(), ping.size());
    check(broken.take() == PacketDecoder::Result::BadMac, "framing: stays broken after a bad MAC");

    // Random round trips, in random chunks.
    FakeRandom random(42);
    PacketEncoder encoder;
    PacketDecoder receiver;
    auto key = counting(32, 0x40);
    encoder.key(key.data(), key.size());
    receiver.key(key.data(), key.size());
    bool all = true;
    for (int i = 0; i < 300; ++i) {
        uint8_t pick[3];
        random.fill(pick, 3);
        std::vector<uint8_t> payload((size_t(pick[0]) << 4 | pick[1]) % 5000);
        random.fill(payload.data(), payload.size());
        std::vector<uint8_t> packet;
        all &= encoder.encode(pick[2], payload.data(), payload.size(), packet);
        size_t at = 0;
        PacketDecoder::Result result = PacketDecoder::Result::NeedMore;
        while (at < packet.size()) {
            uint8_t chunk;
            random.fill(&chunk, 1);
            size_t size = std::min<size_t>(packet.size() - at, chunk % 64 + 1);
            receiver.push(packet.data() + at, size);
            at += size;
            result = receiver.take();
            if (result != PacketDecoder::Result::NeedMore)
                break;
        }
        all &= at == packet.size() && result == PacketDecoder::Result::Packet && receiver.cmd() == pick[2] && receiver.payload() == payload;
    }
    check(all, "framing: 300 random packets round trip in random chunks");
    std::vector<uint8_t> big(65536), out;
    check(!encoder.encode(1, big.data(), big.size(), out), "framing: more than 65535 bytes refused");
    check(encoder.encode(1, big.data(), 65535, out) && out.size() == 65535 + 7, "framing: 65535 bytes fit");
}

void testProtobuf()
{
    ProtoWriter writer;
    writer.varint(1, 300);
    writer.string(2, "hi");
    ProtoWriter empty;
    writer.message(3, empty);
    writer.varint(536870911, 1);
    writer.varint(5, ~0ull);
    auto& data = writer.data();
    ProtoReader reader(data.data(), data.size());
    ProtoField field;
    std::vector<uint32_t> numbers;
    while (reader.next(field))
        numbers.push_back(field.number);
    check(!reader.failed() && numbers == std::vector<uint32_t>({ 1, 2, 3, 536870911, 5 }), "protobuf: fields read back in order");
    uint64_t value = 0;
    check(protoFindVarint(data.data(), data.size(), 1, value) && value == 300, "protobuf: varint 300");
    check(protoFindVarint(data.data(), data.size(), 5, value) && value == ~0ull, "protobuf: ten-byte varint");
    check(protoFindBytes(data.data(), data.size(), 3, field) && field.size == 0, "protobuf: an empty message is still written");
    check(!protoFindBytes(data.data(), data.size(), 9, field), "protobuf: a missing field isn't found");

    auto refused = [](std::vector<uint8_t> bytes) {
        ProtoReader r(bytes.data(), bytes.size());
        ProtoField f;
        while (r.next(f)) { }
        return r.failed();
    };
    check(refused({ 0x12, 0x05, 'a' }), "protobuf: a length past the end is refused");
    check(refused({ 0x0b }), "protobuf: a group is refused");
    check(refused({ 0x08, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01 }), "protobuf: an eleven-byte varint is refused");
    check(refused({ 0x08 }), "protobuf: a varint cut short is refused");
    check(refused({ 0x00, 0x01 }), "protobuf: field 0 is refused");

    // Random bytes never read past the end.
    FakeRandom random(7);
    bool safe = true;
    for (int i = 0; i < 20000; ++i) {
        uint8_t size;
        random.fill(&size, 1);
        std::vector<uint8_t> bytes(size % 40);
        random.fill(bytes.data(), bytes.size());
        ProtoReader r(bytes.data(), bytes.size());
        ProtoField f;
        while (r.next(f)) {
            if (f.wireType == 2)
                safe &= f.data >= bytes.data() && f.data + f.size <= bytes.data() + bytes.size();
        }
    }
    check(safe, "protobuf: 20000 random inputs stay inside their bytes");
}

void testRsa(VectorSection& v)
{
    auto n = fromHex(v["n"]);
    auto msg = fromHex(v["msg"]);
    auto sig = fromHex(v["sig"]);
    auto verify = [&](const std::vector<uint8_t>& m, const std::vector<uint8_t>& s) {
        return rsaVerifySha1(n.data(), n.size(), kApServerExponent, sizeof(kApServerExponent), m.data(), m.size(), s.data(), s.size());
    };
    check(n.size() == 256 && verify(msg, sig), "rsa: openssl's signature verifies");
    auto otherMsg = msg;
    otherMsg[0] ^= 1;
    check(!verify(otherMsg, sig), "rsa: another message fails");
    auto otherSig = sig;
    otherSig[100] ^= 1;
    check(!verify(msg, otherSig), "rsa: a changed signature fails");
    check(!verify(msg, std::vector<uint8_t>(sig.begin() + 1, sig.end())), "rsa: a short signature fails");
    check(!verify(msg, n), "rsa: the modulus itself as a signature fails");
    check(!verify(msg, std::vector<uint8_t>(256, 0xff)), "rsa: a signature over the modulus fails");
    check(!verify(msg, std::vector<uint8_t>(256, 0)), "rsa: zero fails");
    check(!rsaVerifySha1(apServerModulus(), kApServerModulusBytes, kApServerExponent, sizeof(kApServerExponent), msg.data(), msg.size(),
              sig.data(), sig.size()),
        "rsa: the test signature fails under the service's key");
    check(apServerModulus()[0] & 0x80, "rsa: the service's modulus is a full 2048 bits");
}

void testDh(VectorSection& v)
{
    DiffieHellman client;
    auto priv = fromHex(v["client_private"]);
    check(client.setPrivateKey(priv.data(), priv.size()), "dh: client key set");
    auto gs = fromHex(v["gs"]);
    std::vector<uint8_t> secret;
    check(client.sharedSecret(gs.data(), gs.size(), secret), "dh: shared secret");
    check(toHex(secret) == v["secret"] && secret.size() == 95, "dh: secret written without its leading zero byte");

    DiffieHellman server;
    auto serverPriv = fromHex(v["server_private"]);
    server.setPrivateKey(serverPriv.data(), serverPriv.size());
    check(server.publicKey() == gs, "dh: the server key gives gs");
    std::vector<uint8_t> other;
    server.sharedSecret(client.publicKey().data(), client.publicKey().size(), other);
    check(other == secret, "dh: both sides agree");

    std::vector<uint8_t> acc;
    for (int round = 0; round < 2; ++round)
        for (int i = 0; i < 256; ++i)
            acc.push_back(static_cast<uint8_t>(i));
    acc.push_back('a');
    acc.push_back('c');
    acc.push_back('c');
    check(acc.size() == std::stoul(v["acc_size"]), "kdf: acc is the vector's size");
    SessionKeys keys;
    deriveSessionKeys(secret, acc, keys);
    check(toHex(std::vector<uint8_t>(keys.challenge.begin(), keys.challenge.end())) == v["challenge"], "kdf: challenge");
    check(toHex(std::vector<uint8_t>(keys.send.begin(), keys.send.end())) == v["send"], "kdf: send key");
    check(toHex(std::vector<uint8_t>(keys.receive.begin(), keys.receive.end())) == v["recv"], "kdf: receive key");
    std::vector<uint8_t> padded(1, 0);
    padded.insert(padded.end(), secret.begin(), secret.end());
    SessionKeys wrong;
    deriveSessionKeys(padded, acc, wrong);
    check(toHex(std::vector<uint8_t>(wrong.challenge.begin(), wrong.challenge.end())) == v["challenge_padded"]
            && wrong.challenge != keys.challenge,
        "kdf: a padded secret gives the other answer");

    std::vector<uint8_t> zero(96, 0), one(1, 1), prime(dhPrime(), dhPrime() + kDhPrimeBytes);
    check(!client.sharedSecret(zero.data(), zero.size(), other), "dh: zero refused");
    check(!client.sharedSecret(one.data(), one.size(), other), "dh: one refused");
    check(!client.sharedSecret(prime.data(), prime.size(), other), "dh: the prime refused");
}

void testMessages()
{
    std::vector<uint8_t> pub(96, 0x11);
    uint8_t nonce[16];
    memset(nonce, 0x22, sizeof(nonce));
    auto hello = buildClientHello(pub, nonce, kPlatformLinuxX8664);
    check(hello.size() > 6 && hello[0] == 0 && hello[1] == 4, "hello: starts 00 04");
    uint32_t length = uint32_t(hello[2]) << 24 | uint32_t(hello[3]) << 16 | uint32_t(hello[4]) << 8 | hello[5];
    check(length == hello.size(), "hello: the length covers the whole message");
    ProtoField buildInfo, field;
    uint64_t value = 0;
    check(protoFindBytes(hello.data() + 6, hello.size() - 6, 10, buildInfo), "hello: build info");
    check(protoFindVarint(buildInfo.data, buildInfo.size, 10, value) && value == kProductClient, "hello: product");
    check(protoFindVarint(buildInfo.data, buildInfo.size, 30, value) && value == kPlatformLinuxX8664, "hello: platform");
    check(protoFindVarint(buildInfo.data, buildInfo.size, 40, value) && value == kClientVersion, "hello: version");
    check(protoFindBytes(hello.data() + 6, hello.size() - 6, 60, field) && field.size == 16, "hello: 16-byte nonce");
    check(protoFindBytes(hello.data() + 6, hello.size() - 6, 70, field) && field.size == 1 && field.data[0] == 0x1e, "hello: padding");

    ApChallenge challenge;
    uint32_t code = 0;
    uint8_t refused[] = { 0xf2, 0x01, 0x02, 0x50, 0x0c };
    check(parseApResponse(refused, sizeof(refused), challenge, code) == ApResponseKind::LoginFailed && code == 12, "response: login failed");
    uint8_t upgrade[] = { 0xa2, 0x01, 0x00 };
    check(parseApResponse(upgrade, sizeof(upgrade), challenge, code) == ApResponseKind::Upgrade, "response: upgrade");
    uint8_t emptyChallenge[] = { 0x52, 0x00 };
    check(parseApResponse(emptyChallenge, sizeof(emptyChallenge), challenge, code) == ApResponseKind::Malformed, "response: no gs");
    check(parseApResponse(nullptr, 0, challenge, code) == ApResponseKind::Malformed, "response: nothing");

    std::array<uint8_t, 20> answer;
    answer.fill(0x33);
    auto response = buildClientResponse(answer);
    length = uint32_t(response[0]) << 24 | uint32_t(response[1]) << 16 | uint32_t(response[2]) << 8 | response[3];
    ProtoField a, b, c;
    check(length == response.size(), "client response: length covers it");
    check(protoFindBytes(response.data() + 4, response.size() - 4, 10, a) && protoFindBytes(a.data, a.size, 10, b)
            && protoFindBytes(b.data, b.size, 10, c) && c.size == 20 && c.data[0] == 0x33,
        "client response: the hmac");
    check(protoFindBytes(response.data() + 4, response.size() - 4, 20, a) && !a.size
            && protoFindBytes(response.data() + 4, response.size() - 4, 30, b) && !b.size,
        "client response: empty pow and crypto responses");

    LoginMaterial login;
    login.userName = "someone";
    login.authType = 1;
    login.authData = std::vector<uint8_t>(40, 0x44);
    auto payload = buildLogin(login, "device-1");
    ProtoField credentials, system;
    check(protoFindBytes(payload.data(), payload.size(), 10, credentials) && protoFindBytes(credentials.data, credentials.size, 30, field)
            && field.size == 40,
        "login: auth data");
    check(protoFindVarint(credentials.data, credentials.size, 20, value) && value == 1, "login: auth type");
    check(protoFindBytes(payload.data(), payload.size(), 50, system) && protoFindBytes(system.data, system.size, 100, field)
            && std::string(reinterpret_cast<const char*>(field.data), field.size) == "device-1",
        "login: device id");
    check(protoFindBytes(system.data, system.size, 90, field)
            && std::string(reinterpret_cast<const char*>(field.data), field.size) == systemInformationString(),
        "login: system information string");
    check(protoFindBytes(payload.data(), payload.size(), 70, field)
            && std::string(reinterpret_cast<const char*>(field.data), field.size) == clientVersionString(),
        "login: version string");

    ProtoWriter welcome;
    welcome.string(10, "canon");
    welcome.varint(20, 0);
    welcome.varint(30, 1);
    welcome.bytes(40, std::vector<uint8_t>(64, 0x55));
    ApWelcome parsed;
    check(parseApWelcome(welcome.data().data(), welcome.data().size(), parsed) && parsed.userName == "canon" && parsed.reusableType == 1
            && parsed.reusable.size() == 64,
        "welcome: parsed");
    ProtoWriter noCredential;
    noCredential.string(10, "canon");
    check(!parseApWelcome(noCredential.data().data(), noCredential.data().size(), parsed), "welcome: no reusable credential refused");
    ProtoWriter noType;
    noType.string(10, "canon");
    noType.bytes(40, std::vector<uint8_t>(8, 1));
    check(!parseApWelcome(noType.data().data(), noType.data().size(), parsed), "welcome: no credential type refused");
    ProtoWriter noName;
    noName.bytes(40, std::vector<uint8_t>(8, 1));
    check(!parseApWelcome(noName.data().data(), noName.data().size(), parsed), "welcome: no user name refused");

    ProtoWriter failed;
    failed.varint(10, 13);
    failed.varint(20, 30);
    ApLoginFailure failure;
    check(parseApLoginFailed(failed.data().data(), failed.data().size(), failure) && failure.code == 13 && failure.retryDelay == 30,
        "login failed: code and retry delay");
    check(!parseApLoginFailed(nullptr, 0, failure), "login failed: no code refused");

    std::vector<uint8_t> plain = { 0, 0, 0, 9, 0xf2, 0x01, 0x02, 0x50, 0x0f };
    check(parsePlaintextLoginFailure(plain, code) && code == 15, "plaintext failure: parsed");
    plain[3] = 10;
    check(!parsePlaintextLoginFailure(plain, code), "plaintext failure: wrong length refused");

    bool sentences = true;
    for (uint32_t c : { 0u, 2u, 5u, 9u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 99u }) {
        std::string text = apErrorText(c);
        sentences &= text.size() > 10 && text.back() == '.';
    }
    check(sentences, "login failed: every code has a sentence");
    check(apErrorAction(2) == LoginFailureAction::NextAccessPoint && apErrorAction(12) == LoginFailureAction::Repair
            && apErrorAction(13) == LoginFailureAction::Repair && apErrorAction(11) == LoginFailureAction::Repair
            && apErrorAction(15) == LoginFailureAction::Repair && apErrorAction(17) == LoginFailureAction::Stop
            && apErrorAction(9) == LoginFailureAction::Stop,
        "login failed: actions");

    // Random bytes through every message parser.
    FakeRandom random(99);
    for (int i = 0; i < 20000; ++i) {
        uint8_t size;
        random.fill(&size, 1);
        std::vector<uint8_t> bytes(size);
        random.fill(bytes.data(), bytes.size());
        parseApResponse(bytes.data(), bytes.size(), challenge, code);
        parseApWelcome(bytes.data(), bytes.size(), parsed);
        parseApLoginFailed(bytes.data(), bytes.size(), failure);
        parsePlaintextLoginFailure(bytes, code);
    }
    check(true, "messages: 20000 random inputs through every parser");
}

void testApResolve()
{
    std::vector<std::string> entries;
    check(parseApResolve("{\"accesspoint\":[\"a.example:80\",\"b.example:443\",\"c.example:4070\"]}", entries) && entries.size() == 3,
        "apresolve: three entries");
    auto ordered = orderAccessPoints(entries);
    check(ordered.size() == 3 && ordered[0].port == 443 && ordered[1].port == 4070 && ordered[2].port == 80, "apresolve: 443 first, 80 last");
    check(parseApResolve(" { \"other\" : { \"x\" : [1, true, null, \"\\u00e9\"] } , \"accesspoint\" : [ ] } ", entries) && entries.empty(),
        "apresolve: other keys skipped, empty list allowed");
    check(!parseApResolve("{\"accesspoint\":[\"a:1\"]", entries), "apresolve: cut short refused");
    check(!parseApResolve("{\"accesspoint\":[\"a:1\"]} x", entries), "apresolve: trailing bytes refused");
    check(!parseApResolve("{\"accesspoint\":[1]}", entries), "apresolve: a number entry refused");
    check(!parseApResolve("{\"dealer\":[\"a:1\"]}", entries), "apresolve: no accesspoint key refused");
    check(!parseApResolve("[]", entries), "apresolve: not an object refused");
    check(!parseApResolve(std::string(20, '[') + std::string(20, ']'), entries), "apresolve: deep nesting refused");
    std::string deep = "{\"x\":" + std::string(40, '[') + std::string(40, ']') + ",\"accesspoint\":[]}";
    check(!parseApResolve(deep, entries), "apresolve: nesting past the cap refused");
    std::string many = "{\"accesspoint\":[";
    for (int i = 0; i < 50; ++i)
        many += std::string(i ? "," : "") + "\"h" + std::to_string(i) + ".example:443\"";
    many += "]}";
    check(parseApResolve(many, entries) && entries.size() == kMaxAccessPoints, "apresolve: capped at 32 entries");

    ApAddress address;
    check(parseApAddress("ap-gew4.spotify.com:4070", address) && address.port == 4070, "address: host and port");
    check(!parseApAddress("host:0", address) && !parseApAddress("host:65536", address) && !parseApAddress("host:", address)
            && !parseApAddress(":443", address) && !parseApAddress("host", address) && !parseApAddress("ho st:443", address)
            && !parseApAddress("host:44a", address) && !parseApAddress("host:4430000", address),
        "address: bad ones refused");
    ordered = orderAccessPoints({ "a:443", "a:443", "bad", "b:80" });
    check(ordered.size() == 2, "apresolve: duplicates and bad entries dropped");

    FakeClock clock;
    FakeHttpClient http;
    http.answer(kApResolveUrl, 200, "{\"accesspoint\":[\"a.example:80\",\"b.example:443\"]}");
    ApResolver resolver(http, clock);
    check(resolver.current() == ApAddress { "b.example", 443 } && resolver.fromService(), "resolver: first from the service");
    resolver.markFailed();
    check(resolver.current() == ApAddress { "a.example", 80 }, "resolver: next after a failure");
    resolver.markFailed();
    check(resolver.current() == ApAddress { "b.example", 443 } && http.requests().size() == 1, "resolver: wraps around, cached for the run");
    check(http.requests()[0].timeoutMs == kApResolveTimeoutMs && http.requests()[0].method == "GET", "resolver: GET with a timeout");
    clock.advance(kRefetchMs);
    resolver.markFailed();
    resolver.markFailed();
    check(http.requests().size() == 1, "resolver: markFailed never asks, so the network thread doesn't wait");
    check(resolver.current() == ApAddress { "b.example", 443 } && http.requests().size() == 2, "resolver: the next current() asks again after ten minutes");

    FakeHttpClient down;
    ApResolver fallback(down, clock);
    check(fallback.current() == kFallbackAccessPoints[0] && !fallback.fromService() && fallback.size() == 2, "resolver: fallback when down");
    fallback.markFailed();
    check(fallback.current() == kFallbackAccessPoints[1], "resolver: fallback port 80 next");
    FakeHttpClient error;
    error.answer(kApResolveUrl, 503, "{\"accesspoint\":[\"a:443\"]}");
    ApResolver status(error, clock);
    check(status.current() == kFallbackAccessPoints[0], "resolver: fallback on a 503");
    FakeHttpClient junk;
    junk.answer(kApResolveUrl, 200, "{\"accesspoint\":[\"bad\"]}");
    ApResolver unusable(junk, clock);
    check(unusable.current() == kFallbackAccessPoints[0], "resolver: fallback when nothing is usable");

    FakeRandom random(5);
    static const char alphabet[] = "{}[]\":,\\ae0 accesspoint";
    for (int i = 0; i < 20000; ++i) {
        uint8_t bytes[48];
        random.fill(bytes, sizeof(bytes));
        std::string text;
        for (size_t j = 0; j < bytes[0] % 47; ++j)
            text += alphabet[bytes[j + 1] % (sizeof(alphabet) - 1)];
        parseApResolve(text, entries);
        orderAccessPoints(entries);
    }
    check(true, "apresolve: 20000 random inputs");
}

void testCredentialStore()
{
    LoginMaterial login;
    login.userName = "canon";
    login.authType = 1;
    login.authData = std::vector<uint8_t>(96, 0x66);
    std::string text;
    check(encodeCredential(login, text) && text.size() == 4 + 2 + 5 + 4 + 2 + 96, "credential: encoded");
    LoginMaterial back;
    check(decodeCredential(text, back) && back.userName == "canon" && back.authType == 1 && back.authData == login.authData,
        "credential: decoded");
    bool cut = true;
    for (size_t size = 0; size < text.size(); ++size)
        cut &= !decodeCredential(text.substr(0, size), back);
    check(cut, "credential: every truncation refused");
    check(!decodeCredential(text + "x", back), "credential: trailing bytes refused");
    std::string version = text;
    version[3] = 2;
    check(!decodeCredential(version, back), "credential: another version refused");
    LoginMaterial noName = login;
    noName.userName.clear();
    check(!encodeCredential(noName, text), "credential: no user name refused");
    LoginMaterial huge = login;
    huge.authData.resize(kMaxStoredCredential + 1);
    check(!encodeCredential(huge, text), "credential: over the cap refused");

    FakeStorage storage;
    storage.write(kDeviceIdFile, "abc\n");
    CredentialStore store(storage, true);
    check(store.save(login) && storage.exists(kCredentialFile), "store: saved");
    std::string stored;
    storage.read(kCredentialFile, stored);
    encodeCredential(login, text);
    check(stored == text, "store: the file holds the credential and user name only");
    check(store.load(back) && back.authData == login.authData, "store: loads back");
    check(store.forget() && !storage.exists(kCredentialFile), "store: forget deletes it");
    check(!store.load(back), "store: nothing after forget");

    storage.write(kCredentialFile, "CNC\x01garbage");
    check(!store.load(back) && !storage.exists(kCredentialFile), "store: a bad file is wiped");

    FakeStorage off;
    CredentialStore notKept(off, false);
    check(!notKept.save(login) && !off.exists(kCredentialFile), "store: nothing written with persistent login off");
    encodeCredential(login, text);
    off.write(kCredentialFile, text);
    check(!notKept.load(back) && !off.exists(kCredentialFile), "store: an old file goes with persistent login off");

    FakeStorage failing;
    failing.setFailWrites(true);
    CredentialStore broken(failing, true);
    check(!broken.save(login), "store: a failed write is reported");

    FakeRandom random(11);
    for (int i = 0; i < 20000; ++i) {
        uint8_t bytes[64];
        random.fill(bytes, sizeof(bytes));
        std::string fuzz(reinterpret_cast<char*>(bytes), bytes[0] % 64);
        if (i % 2)
            fuzz.replace(0, std::min<size_t>(4, fuzz.size()), "CNC\x01");
        decodeCredential(fuzz, back);
    }
    check(true, "credential: 20000 random files");
}

} // namespace

int main()
{
    auto vectors = loadVectors("test/vectors/ap.txt");
    check(vectors.count("shannon") && vectors.count("rsa") && vectors.count("dh"), "vectors loaded");
    testShannon(vectors["shannon"]);
    testFraming(vectors["shannon"]);
    testProtobuf();
    testRsa(vectors["rsa"]);
    testDh(vectors["dh"]);
    testMessages();
    testApResolve();
    testCredentialStore();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
