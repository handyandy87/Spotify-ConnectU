// login5: the access token for spclient and the dealer, from the reusable credential the access
// point's welcome gave. A POST of a LoginRequest protobuf to kLogin5Url, answered with a
// LoginResponse that holds the token and its lifetime, an error, or a hashcash challenge to solve
// and send back with the login context.
//
// TokenProvider keeps the token in memory with its expiry and fetches a new one when less than
// kTokenMarginMs is left, or when a caller says the old one was refused. The credential it signs in
// with is the welcome's, or the fresher one a LoginOk hands back, and stays in memory.
#pragma once

#include "Clock.h"
#include "HttpClient.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace App {

inline constexpr const char* kLogin5Url = "https://login5.spotify.com/v3/login";
constexpr uint32_t kLogin5TimeoutMs = 10000;
constexpr int kLogin5Tries = 3;
// The token counts as gone this long before it runs out.
constexpr uint64_t kTokenMarginMs = 60 * 1000;
// When the server gives no lifetime.
constexpr uint32_t kDefaultTokenSeconds = 3600;
// Hashcash gives up after this many tries, about two seconds on the console's CPU.
constexpr uint64_t kMaxHashcashTries = 1u << 22;
// And after this long, checked every kHashcashClockEvery tries, so a slow core stops sooner.
constexpr uint64_t kMaxHashcashMs = 2000;
constexpr uint64_t kHashcashClockEvery = 1024;

// LoginError from login5.proto.
enum class Login5Error {
    Unknown = 0,
    InvalidCredentials = 1,
    BadRequest = 2,
    UnsupportedLoginProtocol = 3,
    Timeout = 4,
    UnknownIdentifier = 5,
    TooManyAttempts = 6,
    InvalidPhoneNumber = 7,
    TryAgainLater = 8,
};

struct Login5Request {
    std::string clientId;
    std::string deviceId;
    std::string userName;
    std::vector<uint8_t> credential;
    // Both set when answering a challenge.
    std::vector<uint8_t> loginContext;
    std::vector<uint8_t> hashcashSuffix;
};

std::vector<uint8_t> encodeLogin5Request(const Login5Request&);

struct Login5Response {
    enum class Kind { Ok, Error, Challenge };
    Kind kind { Kind::Error };
    // Ok's.
    std::string userName;
    std::string accessToken;
    std::vector<uint8_t> storedCredential;
    uint32_t expiresInSeconds { 0 };
    // Error's.
    Login5Error error { Login5Error::Unknown };
    // Challenge's: the context to send back, and the hashcash when there is one. A challenge
    // with only a code (SMS) challenge has hasHashcash false.
    std::vector<uint8_t> loginContext;
    bool hasHashcash { false };
    std::vector<uint8_t> hashcashPrefix;
    uint32_t hashcashLength { 0 };
};

// False when the bytes aren't a LoginResponse with exactly one of ok, error and challenges, or the
// ok has no token.
bool parseLogin5Response(const uint8_t* data, size_t size, Login5Response&);

// The 16-byte suffix whose SHA-1 with the prefix ends in length zero bits, found from the login
// context the way the service asks. False when maxTries ran out first, when maxMs passed on the
// clock (none given, no time limit), or when length is past 64.
bool solveHashcash(const std::vector<uint8_t>& loginContext, const std::vector<uint8_t>& prefix, uint32_t length,
    std::vector<uint8_t>& suffix, uint64_t maxTries = kMaxHashcashTries, const Clock* clock = nullptr, uint64_t maxMs = kMaxHashcashMs);

const char* login5ErrorName(Login5Error);

class TokenProvider {
public:
    enum class Result {
        Ok,
        // The credential was refused: signing in again on the access point might fix it.
        Refused,
        // No answer, a server error or a try-again: later might work.
        Unavailable,
    };

    TokenProvider(HttpClient&, Clock&, std::string clientId, std::string deviceId);
    ~TokenProvider();

    // The credential to sign in with, copied. Drops the token there was.
    void setCredential(const std::string& userName, const std::vector<uint8_t>& credential);
    // Wipes the credential and the token.
    void clear();
    bool hasCredential() const { return !m_credential.empty(); }

    // The token, a new one when the cached one is near its end or force is set.
    Result token(std::string& out, bool force = false);
    // Whether a token is held that has more than margin left.
    bool fresh(uint64_t marginMs = kTokenMarginMs) const;
    // Monotonic ms the token runs out at, 0 with none.
    uint64_t expiresAt() const { return m_expiresAt; }
    const std::string& userName() const { return m_userName; }
    // How many tokens it fetched, for the tests and the log.
    int fetches() const { return m_fetches; }

    void setLog(std::function<void(const std::string&)> log) { m_log = std::move(log); }

private:
    Result fetch();
    void log(const std::string&);

    HttpClient& m_http;
    Clock& m_clock;
    std::string m_clientId;
    std::string m_deviceId;
    std::string m_userName;
    std::vector<uint8_t> m_credential;
    std::string m_token;
    uint64_t m_expiresAt { 0 };
    int m_fetches { 0 };
    std::function<void(const std::string&)> m_log;
};

const char* tokenResultName(TokenProvider::Result);

} // namespace App
