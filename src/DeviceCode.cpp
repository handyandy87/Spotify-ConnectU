#include "DeviceCode.h"

#include "Json.h"

#include <algorithm>
#include <cstring>

namespace App {

namespace {

void wipeString(std::string& text)
{
    if (!text.empty())
        memset(&text[0], 0, text.size());
    text.clear();
}

// A JSON string the parser made, wiped in place. The tree is the caller's own and about to go.
void wipeJsonString(const JsonValue& value)
{
    wipeString(const_cast<std::string&>(value.string()));
}

void appendForm(std::string& out, const char* name, const std::string& value)
{
    static const char digits[] = "0123456789ABCDEF";
    if (!out.empty())
        out += '&';
    out += name;
    out += '=';
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~')
            out += static_cast<char>(c);
        else {
            out += '%';
            out += digits[c >> 4];
            out += digits[c & 15];
        }
    }
}

// Printable ASCII with no space, as a device code and a token are.
bool printableToken(const std::string& text, size_t max)
{
    if (text.empty() || text.size() > max)
        return false;
    for (unsigned char c : text)
        if (c <= 0x20 || c >= 0x7f)
            return false;
    return true;
}

bool userCodeShape(const std::string& text)
{
    if (text.empty() || text.size() > kMaxUserCode)
        return false;
    for (unsigned char c : text)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return false;
    return true;
}

// An https link with nothing in it a page could take as markup.
bool httpsLink(const std::string& text)
{
    if (text.size() <= 8 || text.size() > kMaxDeviceCodeUrl || text.compare(0, 8, "https://"))
        return false;
    for (unsigned char c : text)
        if (c <= 0x20 || c >= 0x7f || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\' || c == '`')
            return false;
    return true;
}

uint32_t clampSeconds(const JsonValue& value, uint32_t fallback, uint32_t low, uint32_t high)
{
    if (value.type() != JsonValue::Type::Number)
        return fallback;
    double seconds = value.number();
    if (!(seconds >= low))
        return low;
    if (seconds > high)
        return high;
    return static_cast<uint32_t>(seconds);
}

JsonLimits answerLimits()
{
    JsonLimits limits;
    limits.maxBytes = kMaxDeviceCodeAnswer;
    limits.maxDepth = 4;
    limits.maxValues = 64;
    return limits;
}

// The OAuth error names worth a log line. Anything else is "other", so the server's text never
// reaches the log.
const char* errorName(const std::string& error)
{
    for (const char* name : { "authorization_pending", "slow_down", "access_denied", "expired_token", "invalid_client",
             "unauthorized_client", "invalid_scope", "invalid_request", "invalid_grant", "unsupported_grant_type" })
        if (error == name)
            return name;
    return "other";
}

bool unavailable(const HttpClientResponse& response)
{
    return response.status == 0 || response.status >= 500 || response.status == 429;
}

} // namespace

const char* deviceCodeStatusName(DeviceCode::Status status)
{
    switch (status) {
    case DeviceCode::Status::Idle: return "idle";
    case DeviceCode::Status::Requesting: return "requesting";
    case DeviceCode::Status::Waiting: return "waiting";
    case DeviceCode::Status::Expired: return "expired";
    case DeviceCode::Status::Error: return "error";
    case DeviceCode::Status::Done: return "done";
    }
    return "";
}

DeviceCode::DeviceCode(HttpClient& http, Clock& clock, std::string clientId, Callbacks callbacks)
    : m_http(http)
    , m_clock(clock)
    , m_clientId(std::move(clientId))
    , m_callbacks(std::move(callbacks))
{
}

DeviceCode::~DeviceCode()
{
    wipe();
}

void DeviceCode::log(const std::string& line)
{
    if (m_callbacks.log)
        m_callbacks.log(line);
}

void DeviceCode::wipe()
{
    wipeString(m_deviceCode);
    m_userCode.clear();
    m_url.clear();
    m_link.clear();
    m_expiresAt = 0;
}

void DeviceCode::start()
{
    wipe();
    m_status = Status::Requesting;
    m_failures = 0;
    m_intervalMs = kDefaultPollSeconds * 1000;
    m_nextAt = m_clock.monotonicMs();
}

void DeviceCode::stop()
{
    wipe();
    m_status = Status::Idle;
    m_failures = 0;
}

void DeviceCode::finish(Status status)
{
    wipe();
    m_status = status;
}

int64_t DeviceCode::expiresInMs() const
{
    uint64_t now = m_clock.monotonicMs();
    if (m_status != Status::Waiting || now >= m_expiresAt)
        return 0;
    return static_cast<int64_t>(m_expiresAt - now);
}

void DeviceCode::step()
{
    uint64_t now = m_clock.monotonicMs();
    if (m_status == Status::Waiting && now >= m_expiresAt) {
        log("pairing code: the code ran out with no approval");
        finish(Status::Expired);
        return;
    }
    if (!running() || now < m_nextAt)
        return;
    if (m_status == Status::Requesting)
        authorize();
    else
        poll();
}

bool DeviceCode::requestDue() const
{
    uint64_t now = m_clock.monotonicMs();
    if (!running() || now < m_nextAt)
        return false;
    return !(m_status == Status::Waiting && now >= m_expiresAt);
}

void DeviceCode::failed(const char* what)
{
    ++m_failures;
    if (m_failures >= kDeviceCodeTries) {
        log(std::string("pairing code: ") + what + ", giving up after " + std::to_string(m_failures) + " tries");
        finish(Status::Error);
        return;
    }
    uint32_t wait = kDeviceCodeBackoffMs << (m_failures - 1);
    if (m_status == Status::Waiting && wait < m_intervalMs)
        wait = m_intervalMs;
    log(std::string("pairing code: ") + what + ", try " + std::to_string(m_failures) + " of " + std::to_string(kDeviceCodeTries)
        + ", again in " + std::to_string(wait) + " ms");
    m_nextAt = m_clock.monotonicMs() + wait;
}

void DeviceCode::authorize()
{
    HttpClientRequest request;
    request.method = "POST";
    request.url = kDeviceAuthorizeUrl;
    request.timeoutMs = kDeviceCodeTimeoutMs;
    request.headers = { { "Content-Type", "application/x-www-form-urlencoded" }, { "Accept", "application/json" } };
    appendForm(request.body, "client_id", m_clientId);
    appendForm(request.body, "scope", kDeviceCodeScopes);
    appendForm(request.body, "intent", "login");
    HttpClientResponse response;
    bool answered = m_http.perform(request, response);
    if (!answered || unavailable(response)) {
        if (answered)
            log("pairing code: authorize, status " + std::to_string(response.status) + ", " + std::to_string(response.body.size()) + " bytes");
        else
            log("pairing code: authorize, no answer");
        failed("no code");
        return;
    }
    m_failures = 0;
    JsonValue answer;
    bool parsed = response.body.size() <= kMaxDeviceCodeAnswer && parseJson(response.body, answer, answerLimits()) && answer.isObject();
    std::string error = parsed && answer["error"].isString() ? errorName(answer["error"].string()) : "";
    log("pairing code: authorize, status " + std::to_string(response.status) + ", " + std::to_string(response.body.size()) + " bytes"
        + (error.empty() ? "" : ", " + error));
    if (response.status != 200) {
        wipeString(response.body);
        finish(Status::Error);
        return;
    }
    const JsonValue& deviceCode = answer["device_code"];
    const JsonValue& userCode = answer["user_code"];
    const JsonValue& url = answer["verification_uri"];
    const JsonValue& link = answer["verification_uri_complete"];
    bool good = parsed && printableToken(deviceCode.string(), kMaxDeviceCodeSecret) && userCodeShape(userCode.string())
        && httpsLink(url.string()) && (link.isNull() || httpsLink(link.string()))
        && answer["expires_in"].type() == JsonValue::Type::Number
        && (answer["interval"].isNull() || answer["interval"].type() == JsonValue::Type::Number);
    if (!good) {
        log("pairing code: an authorize answer that isn't the shape it has to be");
        if (parsed)
            wipeJsonString(deviceCode);
        wipeString(response.body);
        finish(Status::Error);
        return;
    }
    wipe();
    m_deviceCode = deviceCode.string();
    wipeJsonString(deviceCode);
    wipeString(response.body);
    m_userCode = userCode.string();
    m_url = url.string();
    m_link = link.isNull() ? m_url : link.string();
    uint32_t seconds = clampSeconds(answer["expires_in"], kMinCodeSeconds, kMinCodeSeconds, kMaxCodeSeconds);
    m_intervalMs = clampSeconds(answer["interval"], kDefaultPollSeconds, kMinPollSeconds, kMaxPollSeconds) * 1000;
    uint64_t now = m_clock.monotonicMs();
    m_expiresAt = now + uint64_t(seconds) * 1000;
    m_nextAt = now + m_intervalMs;
    m_status = Status::Waiting;
    log("pairing code: a code of " + std::to_string(m_userCode.size()) + " characters for " + std::to_string(seconds) + " s, polling every "
        + std::to_string(m_intervalMs / 1000) + " s");
}

void DeviceCode::poll()
{
    HttpClientRequest request;
    request.method = "POST";
    request.url = kDeviceTokenUrl;
    request.timeoutMs = kDeviceCodeTimeoutMs;
    request.headers = { { "Content-Type", "application/x-www-form-urlencoded" }, { "Accept", "application/json" } };
    appendForm(request.body, "client_id", m_clientId);
    appendForm(request.body, "grant_type", "urn:ietf:params:oauth:grant-type:device_code");
    appendForm(request.body, "device_code", m_deviceCode);
    HttpClientResponse response;
    bool answered = m_http.perform(request, response);
    wipeString(request.body);
    if (!answered || unavailable(response)) {
        if (answered)
            log("pairing code: poll, status " + std::to_string(response.status) + ", " + std::to_string(response.body.size()) + " bytes");
        else
            log("pairing code: poll, no answer");
        wipeString(response.body);
        failed("no answer to the poll");
        return;
    }
    m_failures = 0;
    JsonValue answer;
    size_t bytes = response.body.size();
    bool parsed = bytes <= kMaxDeviceCodeAnswer && parseJson(response.body, answer, answerLimits()) && answer.isObject();
    wipeString(response.body);
    std::string error = parsed && answer["error"].isString() ? errorName(answer["error"].string()) : "";
    log("pairing code: poll, status " + std::to_string(response.status) + ", " + std::to_string(bytes) + " bytes"
        + (error.empty() ? "" : ", " + error));
    uint64_t now = m_clock.monotonicMs();
    if (response.status == 200) {
        const JsonValue& token = answer["access_token"];
        if (!parsed || !printableToken(token.string(), kMaxAccessToken)) {
            log("pairing code: a token answer with no usable token");
            if (parsed)
                wipeJsonString(token);
            finish(Status::Error);
            return;
        }
        LoginMaterial login;
        login.authType = kAuthTypeSpotifyToken;
        login.authData.assign(token.string().begin(), token.string().end());
        wipeJsonString(token);
        wipeJsonString(answer["refresh_token"]);
        log("pairing code: approved, a token of " + std::to_string(login.authData.size()) + " bytes");
        finish(Status::Done);
        if (m_callbacks.login)
            m_callbacks.login(login);
        login.wipe();
        return;
    }
    if (error == "authorization_pending") {
        m_nextAt = now + m_intervalMs;
        return;
    }
    if (error == "slow_down") {
        m_intervalMs = std::min<uint32_t>(m_intervalMs + kSlowDownSeconds * 1000, kMaxPollSeconds * 1000);
        m_nextAt = now + m_intervalMs;
        log("pairing code: polling every " + std::to_string(m_intervalMs / 1000) + " s");
        return;
    }
    finish(error == "expired_token" ? Status::Expired : Status::Error);
}

} // namespace App
