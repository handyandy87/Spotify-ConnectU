// login5 on the Mac: the request it writes, the answers it reads, hashcash, the token's life, and
// bytes that aren't a LoginResponse.

#include "ClientId.h"
#include "FakeDealer.h"
#include "Login5.h"
#include "Sha1.h"
#include "check.h"
#include "fake/FakeClock.h"

using namespace App;

namespace {

void requestShape()
{
    Login5Request request;
    request.clientId = kKeymasterClientId;
    request.deviceId = "dev";
    request.userName = "someone";
    request.credential = { 1, 2, 3 };
    auto bytes = encodeLogin5Request(request);
    ProtoField clientInfo, stored, field;
    bool shape = protoFindBytes(bytes.data(), bytes.size(), 1, clientInfo) && protoFindBytes(clientInfo.data, clientInfo.size, 1, field)
        && protoText(field) == kKeymasterClientId && protoFindBytes(clientInfo.data, clientInfo.size, 2, field) && protoText(field) == "dev"
        && protoFindBytes(bytes.data(), bytes.size(), 100, stored) && protoFindBytes(stored.data, stored.size, 1, field) && protoText(field) == "someone"
        && protoFindBytes(stored.data, stored.size, 2, field) && field.size == 3;
    check(shape, "a LoginRequest with client_info and stored_credential");
    check(!protoFindBytes(bytes.data(), bytes.size(), 3, field) && !protoFindBytes(bytes.data(), bytes.size(), 2, field), "no context or solution on the first try");

    request.loginContext = { 9, 9 };
    request.hashcashSuffix = std::vector<uint8_t>(16, 7);
    bytes = encodeLogin5Request(request);
    ProtoField solutions, solution, hashcash;
    check(protoFindBytes(bytes.data(), bytes.size(), 2, field) && field.size == 2 && protoFindBytes(bytes.data(), bytes.size(), 3, solutions)
            && protoFindBytes(solutions.data, solutions.size, 1, solution) && protoFindBytes(solution.data, solution.size, 1, hashcash)
            && protoFindBytes(hashcash.data, hashcash.size, 1, field) && field.size == 16,
        "an answer carries the context and the hashcash suffix");
}

void responses()
{
    ProtoWriter ok;
    ok.string(1, "someone");
    ok.string(2, "token");
    ok.bytes(3, std::vector<uint8_t> { 4, 5 });
    ok.varint(4, 1800);
    ProtoWriter answer;
    answer.message(1, ok);
    Login5Response response;
    check(parseLogin5Response(answer.data().data(), answer.data().size(), response) && response.kind == Login5Response::Kind::Ok
            && response.accessToken == "token" && response.expiresInSeconds == 1800 && response.storedCredential.size() == 2,
        "an ok");
    ProtoWriter error;
    error.varint(2, 1);
    check(parseLogin5Response(error.data().data(), error.data().size(), response) && response.kind == Login5Response::Kind::Error
            && response.error == Login5Error::InvalidCredentials,
        "an error");
    ProtoWriter noToken;
    ProtoWriter empty;
    empty.string(1, "someone");
    noToken.message(1, empty);
    check(!parseLogin5Response(noToken.data().data(), noToken.data().size(), response), "an ok with no token is refused");
    ProtoWriter both;
    both.message(1, ok);
    both.varint(2, 1);
    check(!parseLogin5Response(both.data().data(), both.data().size(), response), "an ok and an error together are refused");
}

void hashcash()
{
    std::vector<uint8_t> context { 'c', 't', 'x' };
    std::vector<uint8_t> prefix { 1, 2, 3, 4 };
    std::vector<uint8_t> suffix;
    check(solveHashcash(context, prefix, 12, suffix) && suffix.size() == 16, "hashcash finds a suffix");
    std::vector<uint8_t> joined = prefix;
    joined.insert(joined.end(), suffix.begin(), suffix.end());
    auto digest = Sha1::digest(joined.data(), joined.size());
    uint64_t tail = 0;
    for (int i = 12; i < 20; ++i)
        tail = (tail << 8) | digest[i];
    check((tail & 0xfff) == 0, "its SHA-1 ends in 12 zero bits");
    check(!solveHashcash(context, prefix, 65, suffix), "past 64 bits is refused");
    check(!solveHashcash(context, prefix, 40, suffix, 1000), "giving up after the tries");
    // A clock that moves a millisecond each time it's read: 40 bits is out of reach, so the time cap ends it.
    struct TickingClock : Clock {
        mutable uint64_t now { 0 };
        uint64_t monotonicMs() const override { return ++now; }
        uint64_t unixMs() const override { return 0; }
        void sleepMs(uint32_t) override { }
    } ticking;
    check(!solveHashcash(context, prefix, 40, suffix, uint64_t(1) << 40, &ticking, 50) && ticking.now >= 51 && ticking.now < 60,
        "hashcash stops at the time cap, not the tries", std::to_string(ticking.now));
    ticking.now = 0;
    check(solveHashcash(context, prefix, 12, suffix, kMaxHashcashTries, &ticking, 50), "and a solvable one still finishes under a time cap");
}

void tokens()
{
    FakeClock clock;
    FakeSpotify spotify(clock);
    spotify.tokenSeconds = 600;
    TokenProvider provider(spotify, clock, kKeymasterClientId, "dev");
    std::string token;
    check(provider.token(token) == TokenProvider::Result::Refused && spotify.requests.empty(), "no credential is refused without asking");
    provider.setCredential(spotify.userName, spotify.credential);
    check(provider.token(token) == TokenProvider::Result::Ok && token == "tok-1" && provider.fresh(), "a token");
    check(provider.token(token) == TokenProvider::Result::Ok && spotify.tokensIssued == 1, "held until it nears its end");
    clock.advance(600000 - kTokenMarginMs + 1);
    check(!provider.fresh(), "near the end it isn't fresh");
    check(provider.token(token) == TokenProvider::Result::Ok && token == "tok-2", "and the next call gets a new one");
    check(provider.token(token, true) == TokenProvider::Result::Ok && token == "tok-3", "force gets a new one");
    spotify.login = FakeSpotify::Login::Refused;
    check(provider.token(token, true) == TokenProvider::Result::Refused, "a refused credential");
    spotify.login = FakeSpotify::Login::Busy;
    check(provider.token(token, true) == TokenProvider::Result::Unavailable, "a busy server is unavailable");
    spotify.login = FakeSpotify::Login::Challenge;
    check(provider.token(token, true) == TokenProvider::Result::Ok, "a challenge is answered");
    provider.clear();
    check(!provider.hasCredential() && !provider.fresh(), "clear drops the credential and the token");
}

void fuzz()
{
    uint64_t state = 12345;
    auto next = [&] {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    ProtoWriter ok;
    ok.string(1, "someone");
    ok.string(2, "token");
    ok.varint(4, 1800);
    ProtoWriter seed;
    seed.message(1, ok);
    int parsed = 0;
    for (int i = 0; i < 20000; ++i) {
        std::vector<uint8_t> bytes = seed.data();
        int flips = 1 + next() % 4;
        for (int f = 0; f < flips; ++f)
            bytes[next() % bytes.size()] ^= static_cast<uint8_t>(1 + next() % 255);
        if (next() % 4 == 0)
            bytes.resize(next() % (bytes.size() + 1));
        Login5Response response;
        parsed += parseLogin5Response(bytes.data(), bytes.size(), response);
    }
    for (int i = 0; i < 5000; ++i) {
        std::vector<uint8_t> bytes(next() % 64);
        for (auto& b : bytes)
            b = static_cast<uint8_t>(next());
        Login5Response response;
        parsed += parseLogin5Response(bytes.data(), bytes.size(), response);
    }
    check(true, "25000 broken LoginResponses parse or don't without a crash", std::to_string(parsed) + " parsed");
}

} // namespace

int main()
{
    requestShape();
    responses();
    hashcash();
    tokens();
    fuzz();
    printf("%s\n", failures ? "some failed" : "all passed");
    return failures ? 1 : 0;
}
