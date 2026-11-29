#include "Login5.h"

#include "Protobuf.h"
#include "Sha1.h"

#include <cstring>

namespace App {

namespace {

uint64_t readBigEndian64(const uint8_t* p)
{
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i)
        value = value << 8 | p[i];
    return value;
}

void writeBigEndian64(uint8_t* p, uint64_t value)
{
    for (int i = 7; i >= 0; --i) {
        p[i] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

int trailingZeros(uint64_t value)
{
    if (!value)
        return 64;
    int count = 0;
    while (!(value & 1)) {
        value >>= 1;
        ++count;
    }
    return count;
}

std::vector<uint8_t> fieldBytes(const ProtoField& field)
{
    return std::vector<uint8_t>(field.data, field.data + field.size);
}

bool parseHashcashChallenge(const ProtoField& challenges, Login5Response& out)
{
    ProtoReader list(challenges);
    ProtoField challenge;
    while (list.next(challenge)) {
        if (challenge.number != 1 || challenge.wireType != 2)
            continue;
        ProtoReader kinds(challenge);
        ProtoField kind;
        while (kinds.next(kind)) {
            if (kind.number != 1 || kind.wireType != 2 || out.hasHashcash)
                continue;
            ProtoReader hashcash(kind);
            ProtoField field;
            while (hashcash.next(field)) {
                if (field.number == 1 && field.wireType == 2)
                    out.hashcashPrefix = fieldBytes(field);
                else if (field.number == 2 && field.wireType == 0)
                    out.hashcashLength = static_cast<uint32_t>(field.value);
            }
            if (hashcash.failed())
                return false;
            out.hasHashcash = true;
        }
        if (kinds.failed())
            return false;
    }
    return !list.failed();
}

} // namespace

std::vector<uint8_t> encodeLogin5Request(const Login5Request& request)
{
    ProtoWriter clientInfo;
    clientInfo.string(1, request.clientId);
    clientInfo.string(2, request.deviceId);
    ProtoWriter login;
    login.message(1, clientInfo);
    if (!request.loginContext.empty())
        login.bytes(2, request.loginContext);
    if (!request.hashcashSuffix.empty()) {
        // A zero duration, which the service takes.
        ProtoWriter duration;
        ProtoWriter hashcash;
        hashcash.bytes(1, request.hashcashSuffix);
        hashcash.message(2, duration);
        ProtoWriter solution;
        solution.message(1, hashcash);
        ProtoWriter solutions;
        solutions.message(1, solution);
        login.message(3, solutions);
    }
    ProtoWriter stored;
    stored.string(1, request.userName);
    stored.bytes(2, request.credential);
    login.message(100, stored);
    return login.data();
}

bool parseLogin5Response(const uint8_t* data, size_t size, Login5Response& out)
{
    out = Login5Response();
    ProtoReader reader(data, size);
    ProtoField field;
    int answers = 0;
    while (reader.next(field)) {
        if (field.number == 1 && field.wireType == 2) {
            ++answers;
            out.kind = Login5Response::Kind::Ok;
            ProtoReader ok(field);
            ProtoField item;
            while (ok.next(item)) {
                if (item.number == 1 && item.wireType == 2)
                    out.userName = protoText(item);
                else if (item.number == 2 && item.wireType == 2)
                    out.accessToken = protoText(item);
                else if (item.number == 3 && item.wireType == 2)
                    out.storedCredential = fieldBytes(item);
                else if (item.number == 4 && item.wireType == 0)
                    out.expiresInSeconds = static_cast<uint32_t>(item.value);
            }
            if (ok.failed())
                return false;
        } else if (field.number == 2 && field.wireType == 0) {
            ++answers;
            out.kind = Login5Response::Kind::Error;
            out.error = static_cast<Login5Error>(field.value > 8 ? 0 : field.value);
        } else if (field.number == 3 && field.wireType == 2) {
            ++answers;
            out.kind = Login5Response::Kind::Challenge;
            if (!parseHashcashChallenge(field, out))
                return false;
        } else if (field.number == 5 && field.wireType == 2)
            out.loginContext = fieldBytes(field);
    }
    if (reader.failed() || answers != 1)
        return false;
    if (out.kind == Login5Response::Kind::Ok && out.accessToken.empty())
        return false;
    return true;
}

bool solveHashcash(const std::vector<uint8_t>& loginContext, const std::vector<uint8_t>& prefix, uint32_t length,
    std::vector<uint8_t>& suffix, uint64_t maxTries, const Clock* clock, uint64_t maxMs)
{
    if (length > 64)
        return false;
    uint64_t startedAt = clock ? clock->monotonicMs() : 0;
    auto context = Sha1::digest(loginContext.data(), loginContext.size());
    uint64_t target = readBigEndian64(context.data() + 12);
    uint8_t candidate[16];
    for (uint64_t counter = 0; counter < maxTries; ++counter) {
        if (clock && counter % kHashcashClockEvery == kHashcashClockEvery - 1 && clock->monotonicMs() - startedAt >= maxMs)
            return false;
        writeBigEndian64(candidate, target + counter);
        writeBigEndian64(candidate + 8, counter);
        Sha1 hash;
        hash.update(prefix.data(), prefix.size());
        hash.update(candidate, sizeof(candidate));
        auto digest = hash.finish();
        if (trailingZeros(readBigEndian64(digest.data() + 12)) >= static_cast<int>(length)) {
            suffix.assign(candidate, candidate + sizeof(candidate));
            return true;
        }
    }
    return false;
}

const char* login5ErrorName(Login5Error error)
{
    switch (error) {
    case Login5Error::Unknown: return "unknown";
    case Login5Error::InvalidCredentials: return "invalid credentials";
    case Login5Error::BadRequest: return "bad request";
    case Login5Error::UnsupportedLoginProtocol: return "unsupported login protocol";
    case Login5Error::Timeout: return "timeout";
    case Login5Error::UnknownIdentifier: return "unknown identifier";
    case Login5Error::TooManyAttempts: return "too many attempts";
    case Login5Error::InvalidPhoneNumber: return "invalid phone number";
    case Login5Error::TryAgainLater: return "try again later";
    }
    return "unknown";
}

const char* tokenResultName(TokenProvider::Result result)
{
    switch (result) {
    case TokenProvider::Result::Ok: return "ok";
    case TokenProvider::Result::Refused: return "refused";
    case TokenProvider::Result::Unavailable: return "unavailable";
    }
    return "";
}

TokenProvider::TokenProvider(HttpClient& http, Clock& clock, std::string clientId, std::string deviceId)
    : m_http(http)
    , m_clock(clock)
    , m_clientId(std::move(clientId))
    , m_deviceId(std::move(deviceId))
{
}

TokenProvider::~TokenProvider()
{
    clear();
}

void TokenProvider::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

void TokenProvider::setCredential(const std::string& userName, const std::vector<uint8_t>& credential)
{
    clear();
    m_userName = userName;
    m_credential = credential;
}

void TokenProvider::clear()
{
    if (!m_credential.empty())
        memset(m_credential.data(), 0, m_credential.size());
    m_credential.clear();
    if (!m_token.empty())
        memset(&m_token[0], 0, m_token.size());
    m_token.clear();
    m_expiresAt = 0;
}

bool TokenProvider::fresh(uint64_t marginMs) const
{
    return !m_token.empty() && m_clock.monotonicMs() + marginMs < m_expiresAt;
}

TokenProvider::Result TokenProvider::token(std::string& out, bool force)
{
    out.clear();
    if (force || !fresh()) {
        if (force)
            log("login5: a new token, the last one was refused");
        Result result = fetch();
        if (result != Result::Ok)
            return result;
    }
    out = m_token;
    return Result::Ok;
}

TokenProvider::Result TokenProvider::fetch()
{
    if (m_credential.empty())
        return Result::Refused;
    Login5Request request;
    request.clientId = m_clientId;
    request.deviceId = m_deviceId;
    request.userName = m_userName;
    request.credential = m_credential;
    for (int attempt = 0; attempt < kLogin5Tries; ++attempt) {
        auto body = encodeLogin5Request(request);
        HttpClientRequest http;
        http.method = "POST";
        http.url = kLogin5Url;
        http.timeoutMs = kLogin5TimeoutMs;
        http.headers = { { "Content-Type", "application/x-protobuf" }, { "Accept", "application/x-protobuf" } };
        http.body.assign(body.begin(), body.end());
        memset(body.data(), 0, body.size());
        HttpClientResponse response;
        bool answered = m_http.perform(http, response);
        memset(&http.body[0], 0, http.body.size());
        if (!answered) {
            log("login5: no answer: " + response.error);
            return Result::Unavailable;
        }
        if (response.status != 200) {
            log("login5: status " + std::to_string(response.status) + ", " + std::to_string(response.body.size()) + " bytes");
            return response.status >= 500 || response.status == 429 ? Result::Unavailable : Result::Refused;
        }
        Login5Response answer;
        if (!parseLogin5Response(reinterpret_cast<const uint8_t*>(response.body.data()), response.body.size(), answer)) {
            log("login5: an answer that isn't a LoginResponse, " + std::to_string(response.body.size()) + " bytes");
            return Result::Unavailable;
        }
        switch (answer.kind) {
        case Login5Response::Kind::Ok: {
            ++m_fetches;
            uint32_t seconds = answer.expiresInSeconds ? answer.expiresInSeconds : kDefaultTokenSeconds;
            m_token = answer.accessToken;
            memset(&answer.accessToken[0], 0, answer.accessToken.size());
            m_expiresAt = m_clock.monotonicMs() + uint64_t(seconds) * 1000;
            if (!answer.userName.empty())
                m_userName = answer.userName;
            if (!answer.storedCredential.empty()) {
                memset(m_credential.data(), 0, m_credential.size());
                m_credential = answer.storedCredential;
                memset(answer.storedCredential.data(), 0, answer.storedCredential.size());
            }
            log("login5: token, " + std::to_string(m_token.size()) + " bytes, for " + std::to_string(seconds) + " s");
            return Result::Ok;
        }
        case Login5Response::Kind::Error:
            log(std::string("login5: error ") + login5ErrorName(answer.error));
            if (answer.error == Login5Error::Timeout || answer.error == Login5Error::TooManyAttempts
                || answer.error == Login5Error::TryAgainLater)
                return Result::Unavailable;
            return Result::Refused;
        case Login5Response::Kind::Challenge: {
            if (!answer.hasHashcash) {
                log("login5: a challenge other than hashcash");
                return Result::Refused;
            }
            log("login5: hashcash of " + std::to_string(answer.hashcashLength) + " bits");
            std::vector<uint8_t> suffix;
            if (!solveHashcash(answer.loginContext, answer.hashcashPrefix, answer.hashcashLength, suffix, kMaxHashcashTries, &m_clock)) {
                log("login5: hashcash not solved");
                return Result::Unavailable;
            }
            request.loginContext = answer.loginContext;
            request.hashcashSuffix = suffix;
            break;
        }
        }
    }
    log("login5: out of tries");
    return Result::Unavailable;
}

} // namespace App
