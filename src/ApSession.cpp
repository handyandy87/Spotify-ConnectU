#include "ApSession.h"

#include "DiffieHellman.h"
#include "Rsa.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>

namespace App {

struct ApSession::Connection {
    std::unique_ptr<TcpStream> stream;
    PacketEncoder encoder;
    PacketDecoder decoder;
    // What came in after the login went out and before the first packet decoded, which is where a
    // plaintext refusal would be.
    std::vector<uint8_t> early;
    bool decodedOne { false };
};

// One attempt, shared between the thread that calls step() and the sign-in thread. The login and
// the attempt number go in before it runs; the outcome, the refusal, the welcome's credential and
// the connection come back once done is set. Nothing else crosses, and once done is set the
// sign-in thread touches nothing of it or of the session again.
struct ApSession::Attempt {
    LoginMaterial login;
    int number { 0 };
    uint64_t startedAt { 0 };
    Outcome outcome { Outcome::Canceled };
    uint32_t refusal { 0 };
    // The APLoginFailed retry delay in ms, 0 when the server gave none.
    uint32_t retryDelayMs { 0 };
    std::unique_ptr<Connection> connection;
    std::atomic<bool> canceled { false };
    std::mutex lock;
    std::condition_variable ended;
    bool done { false };

    void finish()
    {
        std::lock_guard<std::mutex> locker(lock);
        done = true;
        ended.notify_all();
    }
    bool isDone()
    {
        std::lock_guard<std::mutex> locker(lock);
        return done;
    }
    void wait()
    {
        std::unique_lock<std::mutex> locker(lock);
        ended.wait(locker, [this] { return done; });
    }
};

namespace {

void takeLogin(LoginMaterial& to, LoginMaterial& from)
{
    to.wipe();
    to.userName = std::move(from.userName);
    to.authType = from.authType;
    to.authData = std::move(from.authData);
    from.wipe();
}

std::string hexByte(uint8_t value)
{
    static const char digits[] = "0123456789abcdef";
    return std::string("0x") + digits[value >> 4] + digits[value & 15];
}

std::string addressText(const ApAddress& address)
{
    return address.host + ":" + std::to_string(address.port);
}

bool sameLogin(const LoginMaterial& a, const LoginMaterial& b)
{
    return a.authType == b.authType && a.userName == b.userName && a.authData == b.authData;
}

} // namespace

const char* apStatusName(ApSession::Status status)
{
    switch (status) {
    case ApSession::Status::Idle: return "idle";
    case ApSession::Status::Connecting: return "connecting";
    case ApSession::Status::Ready: return "ready";
    case ApSession::Status::Waiting: return "waiting";
    case ApSession::Status::Failed: return "failed";
    }
    return "";
}

ApSession::ApSession(TcpConnector& connector, HttpClient& http, Clock& clock, Random& random, Options options, Callbacks callbacks)
    : m_connector(connector)
    , m_clock(clock)
    , m_random(random)
    , m_options(std::move(options))
    , m_callbacks(std::move(callbacks))
    , m_resolver(http, clock)
{
    m_resolver.setLog([this](const std::string& line) { log(line); });
}

ApSession::~ApSession()
{
    close();
}

void ApSession::log(const std::string& line)
{
    if (m_callbacks.log)
        m_callbacks.log(line);
}

void ApSession::setStatus(Status status)
{
    if (status == m_status)
        return;
    m_status = status;
    log(std::string("ap: ") + apStatusName(status));
    if (m_callbacks.status)
        m_callbacks.status(status);
}

void ApSession::signIn(LoginMaterial& login)
{
    if (m_running && !m_running->canceled && m_status == Status::Connecting && sameLogin(login, m_login)) {
        log("ap: an attempt with the same credential is under way, joined it");
        login.wipe();
        return;
    }
    if (m_running) {
        log("ap: a new login while an attempt is under way, that attempt is dropped when it ends");
        m_running->canceled = true;
    }
    if (m_connection && m_connection->stream)
        m_connection->stream->close();
    m_connection.reset();
    takeLogin(m_login, login);
    m_attempts = 0;
    m_backoffMs = kFirstBackoffMs;
    m_shortBackoffMs = kFirstBackoffMs;
    m_refusal = 0;
    m_country.clear();
    m_productType.clear();
    m_productInfo.clear();
    log("ap: signing in, auth type " + std::to_string(m_login.authType) + ", " + std::to_string(m_login.authData.size())
        + " bytes of auth data");
    setStatus(Status::Connecting);
}

void ApSession::close()
{
    dropAttempt("closing");
    if (m_connection && m_connection->stream)
        m_connection->stream->close();
    m_connection.reset();
    m_login.wipe();
    setStatus(Status::Idle);
}

bool ApSession::readExact(Connection& connection, Attempt& attempt, uint8_t* out, size_t size, uint64_t deadline)
{
    size_t have = 0;
    while (have < size) {
        if (attempt.canceled)
            return false;
        uint64_t now = m_clock.monotonicMs();
        if (now >= deadline)
            return false;
        uint64_t left = deadline - now;
        int got = connection.stream->read(out + have, size - have, static_cast<uint32_t>(left < 1000 ? left : 1000));
        if (got < 0)
            return false;
        have += static_cast<size_t>(got);
    }
    return true;
}

ApSession::Outcome ApSession::handshake(Connection& connection, Attempt& attempt, uint64_t deadline)
{
    DiffieHellman dh;
    bool keyed = m_options.dhPrivateKey.empty() ? dh.generate(m_random)
                                                : dh.setPrivateKey(m_options.dhPrivateKey.data(), m_options.dhPrivateKey.size());
    uint8_t nonce[16];
    if (!keyed || !m_random.fill(nonce, sizeof(nonce))) {
        log("ap: no random for the key");
        return Outcome::Protocol;
    }
    std::vector<uint8_t> acc = buildClientHello(dh.publicKey(), nonce, m_options.platform);
    if (!connection.stream->write(acc.data(), acc.size()))
        return Outcome::Transport;

    uint8_t lengthBytes[4];
    if (!readExact(connection, attempt, lengthBytes, 4, deadline)) {
        if (attempt.canceled)
            return Outcome::Canceled;
        log("ap: no answer to the hello");
        return m_clock.monotonicMs() >= deadline ? Outcome::Timeout : Outcome::Transport;
    }
    uint32_t length = uint32_t(lengthBytes[0]) << 24 | uint32_t(lengthBytes[1]) << 16 | uint32_t(lengthBytes[2]) << 8 | lengthBytes[3];
    if (length <= 4 || length - 4 > kMaxPlaintextMessage) {
        log("ap: the answer to the hello says " + std::to_string(length) + " bytes");
        return Outcome::Protocol;
    }
    size_t start = acc.size();
    acc.insert(acc.end(), lengthBytes, lengthBytes + 4);
    acc.resize(start + length);
    if (!readExact(connection, attempt, acc.data() + start + 4, length - 4, deadline)) {
        if (attempt.canceled)
            return Outcome::Canceled;
        log("ap: the answer to the hello stopped short");
        return m_clock.monotonicMs() >= deadline ? Outcome::Timeout : Outcome::Transport;
    }

    ApChallenge challenge;
    uint32_t refused = 0;
    switch (parseApResponse(acc.data() + start + 4, length - 4, challenge, refused)) {
    case ApResponseKind::Challenge:
        break;
    case ApResponseKind::LoginFailed:
        attempt.refusal = refused;
        log(std::string("ap: refused at the hello, ") + apErrorName(refused));
        return Outcome::Refused;
    case ApResponseKind::Upgrade:
        log("ap: the server wants a newer client");
        return Outcome::Upgrade;
    case ApResponseKind::Malformed:
        log("ap: the answer to the hello isn't a challenge, " + std::to_string(length) + " bytes");
        return Outcome::Protocol;
    }

    const uint8_t* modulus = m_options.serverModulus.empty() ? apServerModulus() : m_options.serverModulus.data();
    size_t modulusSize = m_options.serverModulus.empty() ? kApServerModulusBytes : m_options.serverModulus.size();
    if (!rsaVerifySha1(modulus, modulusSize, kApServerExponent, sizeof(kApServerExponent), challenge.gs.data(), challenge.gs.size(),
            challenge.signature.data(), challenge.signature.size())) {
        log("ap: the server's DH value isn't signed by the service's key, " + std::to_string(challenge.signature.size())
            + "-byte signature");
        return Outcome::BadSignature;
    }
    std::vector<uint8_t> secret;
    if (!dh.sharedSecret(challenge.gs.data(), challenge.gs.size(), secret)) {
        log("ap: the server's DH value is out of range");
        return Outcome::Protocol;
    }
    SessionKeys keys;
    deriveSessionKeys(secret, acc, keys);
    volatile uint8_t* wipe = secret.data();
    for (size_t i = 0; i < secret.size(); ++i)
        wipe[i] = 0;
    log("ap: challenge, " + std::to_string(challenge.gs.size()) + "-byte DH value signed, secret " + std::to_string(secret.size())
        + " bytes");
    std::vector<uint8_t> response = buildClientResponse(keys.challenge);
    if (!connection.stream->write(response.data(), response.size()))
        return Outcome::Transport;
    connection.encoder.key(keys.send.data(), keys.send.size());
    connection.decoder.key(keys.receive.data(), keys.receive.size());
    return Outcome::Welcome;
}

ApSession::Outcome ApSession::login(Connection& connection, Attempt& attempt, uint64_t deadline)
{
    std::vector<uint8_t> payload = buildLogin(attempt.login, m_options.deviceId);
    std::vector<uint8_t> packet;
    bool encoded = connection.encoder.encode(PacketType::Login, payload.data(), payload.size(), packet);
    volatile uint8_t* wipe = payload.data();
    for (size_t i = 0; i < payload.size(); ++i)
        wipe[i] = 0;
    if (!encoded || !connection.stream->write(packet.data(), packet.size()))
        return Outcome::Transport;
    log("ap: login sent, " + std::to_string(packet.size()) + " bytes");

    uint8_t buffer[2048];
    while (true) {
        auto result = connection.decoder.take();
        if (result == PacketDecoder::Result::Packet) {
            connection.decodedOne = true;
            uint8_t cmd = connection.decoder.cmd();
            const auto& body = connection.decoder.payload();
            if (cmd == PacketType::ApWelcome) {
                ApWelcome welcome;
                if (!parseApWelcome(body.data(), body.size(), welcome)) {
                    log("ap: a welcome that doesn't parse, " + std::to_string(body.size()) + " bytes");
                    return Outcome::Protocol;
                }
                attempt.login.wipe();
                attempt.login.userName = welcome.userName;
                attempt.login.authType = welcome.reusableType;
                attempt.login.authData = welcome.reusable;
                log("ap: welcome, user name " + std::to_string(welcome.userName.size()) + " bytes, reusable credential type "
                    + std::to_string(welcome.reusableType) + ", " + std::to_string(welcome.reusable.size()) + " bytes");
                return Outcome::Welcome;
            }
            if (cmd == PacketType::AuthFailure) {
                ApLoginFailure failure;
                if (!parseApLoginFailed(body.data(), body.size(), failure)) {
                    log("ap: a login failure that doesn't parse, " + std::to_string(body.size()) + " bytes");
                    return Outcome::Protocol;
                }
                attempt.refusal = failure.code;
                attempt.retryDelayMs = failure.retryDelay > 0 ? static_cast<uint32_t>(std::min<int32_t>(failure.retryDelay, kMaxServerDelayS)) * 1000 : 0;
                log("ap: login refused, " + std::string(apErrorName(failure.code)) + " (" + std::to_string(failure.code)
                    + "), retry delay " + std::to_string(failure.retryDelay) + " s");
                return Outcome::Refused;
            }
            log("ap: packet " + hexByte(cmd) + " before the welcome, " + std::to_string(body.size()) + " bytes, dropped");
            continue;
        }
        uint32_t code = 0;
        if (!connection.decodedOne && parsePlaintextLoginFailure(connection.early, code)) {
            attempt.refusal = code;
            log("ap: the challenge answer was refused in plaintext, " + std::string(apErrorName(code)));
            return Outcome::Refused;
        }
        if (result == PacketDecoder::Result::BadMac) {
            log("ap: the first packet after the login has a bad MAC, " + std::to_string(connection.early.size()) + " bytes in");
            return Outcome::Protocol;
        }
        if (attempt.canceled)
            return Outcome::Canceled;
        uint64_t now = m_clock.monotonicMs();
        if (now >= deadline) {
            log("ap: no answer to the login in " + std::to_string(kLoginTimeoutMs) + " ms");
            return Outcome::Timeout;
        }
        uint64_t left = deadline - now;
        int got = connection.stream->read(buffer, sizeof(buffer), static_cast<uint32_t>(left < 1000 ? left : 1000));
        if (got < 0) {
            log("ap: closed while waiting for the welcome");
            return Outcome::Transport;
        }
        if (!connection.decodedOne && connection.early.size() < 64)
            connection.early.insert(connection.early.end(), buffer, buffer + got);
        connection.decoder.push(buffer, static_cast<size_t>(got));
    }
}

std::shared_ptr<ApSession::Attempt> ApSession::newAttempt()
{
    auto attempt = std::make_shared<Attempt>();
    attempt->login.userName = m_login.userName;
    attempt->login.authType = m_login.authType;
    attempt->login.authData = m_login.authData;
    attempt->number = m_attempts + 1;
    attempt->startedAt = m_clock.monotonicMs();
    return attempt;
}

void ApSession::runAttempt(Attempt& attempt)
{
    if (attempt.canceled) {
        attempt.outcome = Outcome::Canceled;
        return;
    }
    ApAddress address = m_resolver.current();
    log("ap: trying " + addressText(address) + ", attempt " + std::to_string(attempt.number) + " of "
        + std::to_string(kAttemptsPerRound));
    auto connection = std::make_unique<Connection>();
    std::string error;
    connection->stream = m_connector.connect(address.host, address.port, kConnectTimeoutMs, kApReceiveBuffer, error);
    if (!connection->stream) {
        log("ap: couldn't connect: " + error);
        attempt.outcome = Outcome::Transport;
        return;
    }
    connection->stream->setWriteTimeout(kWriteTimeoutMs);
    Outcome outcome = attempt.canceled ? Outcome::Canceled : handshake(*connection, attempt, m_clock.monotonicMs() + kHandshakeTimeoutMs);
    if (outcome == Outcome::Welcome)
        outcome = login(*connection, attempt, m_clock.monotonicMs() + kLoginTimeoutMs);
    if (outcome == Outcome::Welcome && attempt.canceled)
        outcome = Outcome::Canceled;
    if (outcome != Outcome::Welcome)
        connection->stream->close();
    else
        attempt.connection = std::move(connection);
    attempt.outcome = outcome;
}

void ApSession::startAttempt()
{
    auto attempt = newAttempt();
    if (!m_options.executor) {
        runAttempt(*attempt);
        finishAttempt(*attempt);
        return;
    }
    m_running = attempt;
    // The job holds the attempt, so done is set when it ends or when the executor drops it unrun.
    struct Job {
        std::shared_ptr<Attempt> attempt;
        ~Job()
        {
            if (attempt)
                attempt->finish();
        }
    };
    auto job = std::make_shared<Job>();
    job->attempt = attempt;
    bool posted = m_options.executor->post(Row::ApSignIn, [this, job] {
        runAttempt(*job->attempt);
        job->attempt->finish();
    });
    if (!posted) {
        log("ap: the sign-in thread took no attempt, so this one runs here");
        m_running.reset();
        job.reset();
        attempt = newAttempt();
        runAttempt(*attempt);
        finishAttempt(*attempt);
    }
}

void ApSession::dropAttempt(const char* why)
{
    if (!m_running)
        return;
    auto attempt = std::move(m_running);
    attempt->canceled = true;
    if (!attempt->isDone()) {
        log(std::string("ap: ") + why + ", waiting for the attempt on the sign-in thread to end");
        attempt->wait();
        log("ap: the sign-in thread's attempt ended " + std::to_string(m_clock.monotonicMs() - attempt->startedAt) + " ms after it started");
    }
    if (attempt->connection && attempt->connection->stream)
        attempt->connection->stream->close();
    attempt->connection.reset();
}

void ApSession::finishAttempt(Attempt& attempt)
{
    if (m_options.executor)
        log("ap: attempt " + std::to_string(attempt.number) + " took " + std::to_string(m_clock.monotonicMs() - attempt.startedAt)
            + " ms on the sign-in thread");
    if (attempt.outcome == Outcome::Welcome) {
        takeLogin(m_login, attempt.login);
        m_connection = std::move(attempt.connection);
        uint64_t now = m_clock.monotonicMs();
        m_pingDeadline = now + kPingTimeoutMs;
        m_pongAckDeadline = 0;
        m_readyAt = now;
        m_lastStepAt = now;
        m_pings = 0;
        m_lastPingAt = 0;
        m_packetCounts.clear();
        m_attempts = 0;
        m_backoffMs = kFirstBackoffMs;
        if (m_callbacks.credential)
            m_callbacks.credential(m_login);
        setStatus(Status::Ready);
        return;
    }
    m_refusal = attempt.refusal;
    if (attempt.outcome == Outcome::Upgrade || (attempt.outcome == Outcome::Refused && apErrorAction(m_refusal) != LoginFailureAction::NextAccessPoint)) {
        if (attempt.outcome == Outcome::Upgrade)
            m_refusal = kUpgradeRequired;
        m_login.wipe();
        setStatus(Status::Failed);
        return;
    }
    m_resolver.markFailed();
    // The server's retry delay is the floor of the next wait, in a round or between rounds.
    uint32_t waitMs = 0;
    if (++m_attempts >= kAttemptsPerRound) {
        waitMs = m_backoffMs;
        log("ap: every attempt this round failed, next round in " + std::to_string(std::max(waitMs, attempt.retryDelayMs)) + " ms");
        m_backoffMs = m_backoffMs * 2 > kMaxBackoffMs ? kMaxBackoffMs : m_backoffMs * 2;
    }
    if (attempt.retryDelayMs > waitMs) {
        log("ap: waiting " + std::to_string(attempt.retryDelayMs) + " ms before the next attempt, the server's retry delay");
        waitMs = attempt.retryDelayMs;
    }
    if (waitMs) {
        m_retryAt = m_clock.monotonicMs() + waitMs;
        setStatus(Status::Waiting);
    }
}

std::string ApSession::packetSummary() const
{
    std::string out;
    for (auto& count : m_packetCounts)
        out += (out.empty() ? "" : ", ") + hexByte(count.first) + " x" + std::to_string(count.second);
    return out.empty() ? "nothing" : out;
}

void ApSession::lost(const char* why)
{
    uint64_t now = m_clock.monotonicMs();
    log(std::string("ap: connection lost: ") + why + ", signing in again");
    log("ap: that connection lasted " + std::to_string((now - m_readyAt) / 1000) + " s, " + std::to_string(m_pings)
        + " pings, got " + packetSummary());
    if (m_connection && m_connection->stream)
        m_connection->stream->close();
    m_connection.reset();
    m_attempts = 0;
    m_backoffMs = kFirstBackoffMs;
    if (now - m_readyAt < kShortSessionMs) {
        log("ap: that was a short session, waiting " + std::to_string(m_shortBackoffMs) + " ms before signing in");
        m_retryAt = now + m_shortBackoffMs;
        m_shortBackoffMs = m_shortBackoffMs * 2 > kMaxBackoffMs ? kMaxBackoffMs : m_shortBackoffMs * 2;
        setStatus(Status::Waiting);
        return;
    }
    m_shortBackoffMs = kFirstBackoffMs;
    setStatus(Status::Connecting);
}

void ApSession::retryNow()
{
    if (m_status != Status::Waiting)
        return;
    log("ap: the page asked to try again now");
    m_retryAt = m_clock.monotonicMs();
}

void ApSession::step(uint32_t waitMs)
{
    if (m_status == Status::Waiting) {
        if (m_clock.monotonicMs() < m_retryAt)
            return;
        if (m_attempts >= kAttemptsPerRound)
            m_attempts = 0;
        setStatus(Status::Connecting);
    }
    if (m_running) {
        if (!m_running->isDone())
            return;
        auto attempt = std::move(m_running);
        if (attempt->canceled || m_status != Status::Connecting) {
            log("ap: dropped attempt " + std::to_string(attempt->number) + ", a newer sign-in replaced it");
            if (attempt->connection && attempt->connection->stream)
                attempt->connection->stream->close();
        } else
            finishAttempt(*attempt);
        return;
    }
    if (m_status == Status::Connecting) {
        startAttempt();
        return;
    }
    if (m_status != Status::Ready || !m_connection)
        return;

    uint64_t stepAt = m_clock.monotonicMs();
    if (stepAt - m_lastStepAt >= kStepGapLogMs)
        log("ap: the socket went unread for " + std::to_string(stepAt - m_lastStepAt) + " ms, the network thread was busy");
    m_lastStepAt = stepAt;
    uint8_t buffer[4096];
    int got = m_connection->stream->read(buffer, sizeof(buffer), waitMs);
    if (got < 0) {
        lost("the server closed it");
        return;
    }
    if (got > 0)
        m_connection->decoder.push(buffer, static_cast<size_t>(got));
    while (m_connection) {
        auto result = m_connection->decoder.take();
        if (result == PacketDecoder::Result::NeedMore)
            break;
        if (result == PacketDecoder::Result::BadMac) {
            lost("a packet with a bad MAC");
            return;
        }
        handlePacket(m_connection->decoder.cmd(), m_connection->decoder.payload());
    }
    if (!m_connection)
        return;
    uint64_t now = m_clock.monotonicMs();
    if (now >= m_pingDeadline)
        lost(("nothing from the server in " + std::to_string(kPingTimeoutMs / 1000) + " s").c_str());
    else if (m_pongAckDeadline && now >= m_pongAckDeadline)
        lost("no pong ack from the server");
}

void ApSession::handlePacket(uint8_t cmd, const std::vector<uint8_t>& payload)
{
    uint64_t now = m_clock.monotonicMs();
    m_pingDeadline = now + kPingTimeoutMs;
    if (m_packetCounts.size() < 64 || m_packetCounts.count(cmd))
        ++m_packetCounts[cmd];
    switch (cmd) {
    case PacketType::Ping:
        ++m_pings;
        if (m_pings == 1)
            log("ap: first ping " + std::to_string(now - m_readyAt) + " ms after the welcome, " + std::to_string(payload.size())
                + " bytes, answered");
        else if (m_pings % kPingLogEvery == 0)
            log("ap: " + std::to_string(m_pings) + " pings answered, the last " + std::to_string((now - m_lastPingAt) / 1000)
                + " s after the one before");
        m_lastPingAt = now;
        if (!send(PacketType::Pong, payload)) {
            lost("the pong didn't go out");
            return;
        }
        m_pongAckDeadline = now + kPongAckTimeoutMs;
        return;
    case PacketType::PongAck:
        m_pongAckDeadline = 0;
        return;
    case PacketType::CountryCode: {
        bool letters = payload.size() == 2;
        for (uint8_t c : payload)
            letters &= (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (letters) {
            m_country.assign(payload.begin(), payload.end());
            log("ap: country code, 2 letters");
        } else
            log("ap: a country code that isn't 2 letters, " + std::to_string(payload.size()) + " bytes");
        break;
    }
    case PacketType::ProductInfo: {
        if (payload.size() <= kMaxProductInfo) {
            m_productInfo.assign(payload.begin(), payload.end());
            m_productType.clear();
            auto open = m_productInfo.find("<type>");
            auto close = open == std::string::npos ? open : m_productInfo.find("</type>", open);
            if (close != std::string::npos && close - open - 6 <= 32)
                m_productType = m_productInfo.substr(open + 6, close - open - 6);
            log("ap: product info, " + std::to_string(payload.size()) + " bytes, premium "
                + (m_productType == "premium" ? "yes" : "no"));
        } else
            log("ap: product info over the cap, " + std::to_string(payload.size()) + " bytes, dropped");
        break;
    }
    default:
        break;
    }
    if (m_callbacks.packet)
        m_callbacks.packet(cmd, payload);
    else if (cmd != PacketType::CountryCode && cmd != PacketType::ProductInfo)
        log("ap: packet " + hexByte(cmd) + " dropped, " + std::to_string(payload.size()) + " bytes");
}

bool ApSession::send(uint8_t cmd, const std::vector<uint8_t>& payload)
{
    if (m_status != Status::Ready || !m_connection)
        return false;
    std::vector<uint8_t> packet;
    if (!m_connection->encoder.encode(cmd, payload.data(), payload.size(), packet))
        return false;
    return m_connection->stream->write(packet.data(), packet.size());
}

} // namespace App
