// The pairing code on the Mac against the fake HTTP client and the fake clock: the requests it
// sends, a code approved, pending and slow_down, refusals, running out, network failures, answers
// that aren't the shape they have to be, and no code or token in the log.

#include "ClientId.h"
#include "DeviceCode.h"
#include "check.h"
#include "fake/FakeClock.h"
#include "fake/FakeHttpClient.h"

using namespace App;

namespace {

const std::string kUserCode = "QWRTZX";
const std::string kSecret = "U0VDUkVULURFVklDRS1DT0RFLTQyNDI0MjQy";
const std::string kToken = "BQtokenvalue0123456789abcdefSECRET";
const std::string kRefresh = "AQrefreshvalue987654321";

std::vector<std::string> allLines;

std::string authorizeAnswer(int interval = 5, int expires = 600, const std::string& link = "https://spotify.com/pair?code=" + kUserCode)
{
    return "{\"device_code\":\"" + kSecret + "\",\"user_code\":\"" + kUserCode
        + "\",\"verification_uri\":\"https://spotify.com/pair\",\"verification_uri_complete\":\"" + link
        + "\",\"expires_in\":" + std::to_string(expires) + ",\"interval\":" + std::to_string(interval) + "}";
}

std::string tokenAnswer()
{
    return "{\"access_token\":\"" + kToken + "\",\"token_type\":\"Bearer\",\"expires_in\":3600,\"refresh_token\":\"" + kRefresh
        + "\",\"scope\":\"streaming\"}";
}

std::string errorAnswer(const char* error)
{
    return std::string("{\"error\":\"") + error + "\"}";
}

struct Rig {
    FakeClock clock;
    FakeHttpClient http;
    std::vector<std::string> lines;
    std::vector<LoginMaterial> logins;
    DeviceCode code { http, clock, kKeymasterClientId, callbacks() };

    DeviceCode::Callbacks callbacks()
    {
        DeviceCode::Callbacks c;
        c.login = [this](LoginMaterial& login) {
            LoginMaterial copy;
            copy.userName = login.userName;
            copy.authType = login.authType;
            copy.authData = std::move(login.authData);
            logins.push_back(std::move(copy));
        };
        c.log = [this](const std::string& line) {
            lines.push_back(line);
            allLines.push_back(line);
        };
        return c;
    }

    // Steps once, then moves the clock to the next request.
    void next()
    {
        code.step();
        if (code.nextAt() > clock.monotonicMs())
            clock.advance(code.nextAt() - clock.monotonicMs());
    }
};

bool logged(const std::vector<std::string>& lines, const std::string& part)
{
    for (auto& line : lines)
        if (line.find(part) != std::string::npos)
            return true;
    return false;
}

void happyPath()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer());
    rig.http.answer(kDeviceTokenUrl, 200, tokenAnswer());
    check(rig.code.status() == DeviceCode::Status::Idle, "happy: idle before start");
    rig.code.start();
    check(rig.code.status() == DeviceCode::Status::Requesting, "happy: requesting after start");
    rig.code.step();
    check(rig.code.status() == DeviceCode::Status::Waiting && rig.code.userCode() == kUserCode && rig.code.url() == "https://spotify.com/pair"
            && rig.code.link() == "https://spotify.com/pair?code=" + kUserCode,
        "happy: waiting with the code, the url and the link");
    check(rig.code.expiresInMs() == 600000 && rig.code.intervalMs() == 5000, "happy: lifetime and interval from the answer");
    auto& first = rig.http.requests()[0];
    check(first.method == "POST" && first.body.find("client_id=65b708073fc0480ea92a077233ca87bd") == 0
            && first.body.find("&scope=app-remote-control%20") != std::string::npos && first.body.find("streaming") != std::string::npos
            && first.body.find("&intent=login") != std::string::npos,
        "happy: the authorize form has the client id, the scopes and the intent", first.body);
    bool formType = false;
    for (auto& header : first.headers)
        formType = formType || (header.first == "Content-Type" && header.second == "application/x-www-form-urlencoded");
    check(formType, "happy: sent as a form");
    rig.code.step();
    check(rig.http.requests().size() == 1, "happy: no poll before the interval");
    rig.clock.advance(5000);
    rig.code.step();
    check(rig.http.requests().size() == 2 && rig.http.requests()[1].url == kDeviceTokenUrl, "happy: a poll after the interval");
    check(rig.code.status() == DeviceCode::Status::Done && rig.logins.size() == 1, "happy: done with one login");
    if (rig.logins.size() == 1)
        check(rig.logins[0].authType == 3 && rig.logins[0].userName.empty()
                && std::string(rig.logins[0].authData.begin(), rig.logins[0].authData.end()) == kToken,
            "happy: the login is the token as auth type 3 with no user name");
    check(rig.code.userCode().empty() && rig.code.url().empty() && rig.code.expiresInMs() == 0, "happy: nothing left to show once done");
}

// What the poll sent, checked by a client that keeps a copy before the code wipes it.
class CopyingHttpClient : public FakeHttpClient {
public:
    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        bodies.push_back(request.body);
        return FakeHttpClient::perform(request, response);
    }
    std::vector<std::string> bodies;
};

void pollForm()
{
    FakeClock clock;
    CopyingHttpClient http;
    http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer());
    http.answer(kDeviceTokenUrl, 400, errorAnswer("authorization_pending"));
    DeviceCode code(http, clock, kKeymasterClientId, { });
    code.start();
    code.step();
    clock.advance(5000);
    code.step();
    check(http.bodies.size() == 2
            && http.bodies[1] == "client_id=65b708073fc0480ea92a077233ca87bd&grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&device_code=" + kSecret,
        "poll: the form has the client id, the grant type and the device code", http.bodies.size() == 2 ? http.bodies[1] : "");
}

void pendingThenSuccess()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer(2));
    rig.http.answer(kDeviceTokenUrl, 400, errorAnswer("authorization_pending"));
    rig.code.start();
    for (int i = 0; i < 4; ++i)
        rig.next();
    check(rig.code.status() == DeviceCode::Status::Waiting && rig.http.requests().size() == 4, "pending: still waiting after three polls");
    check(rig.code.nextAt() == rig.clock.monotonicMs() && rig.code.intervalMs() == 2000, "pending: polls every interval");
    rig.http.answer(kDeviceTokenUrl, 200, tokenAnswer());
    rig.next();
    check(rig.code.status() == DeviceCode::Status::Done && rig.logins.size() == 1, "pending: then done");
}

void slowDown()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer(5));
    rig.http.answer(kDeviceTokenUrl, 400, errorAnswer("slow_down"));
    rig.code.start();
    rig.next();
    uint64_t before = rig.clock.monotonicMs();
    rig.code.step();
    check(rig.code.intervalMs() == 10000 && rig.code.nextAt() == before + 10000 && rig.code.status() == DeviceCode::Status::Waiting,
        "slow_down: 5 s more between polls");
    rig.next();
    rig.code.step();
    check(rig.code.intervalMs() == 15000, "slow_down: and 5 s more again");
    for (int i = 0; i < 20; ++i) {
        rig.next();
        if (rig.code.status() != DeviceCode::Status::Waiting)
            break;
    }
    check(rig.code.intervalMs() <= kMaxPollSeconds * 1000, "slow_down: never past the cap");
}

void endings()
{
    struct Case {
        const char* error;
        DeviceCode::Status want;
    };
    for (Case c : { Case { "access_denied", DeviceCode::Status::Error }, Case { "expired_token", DeviceCode::Status::Expired },
             Case { "invalid_grant", DeviceCode::Status::Error } }) {
        Rig rig;
        rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer());
        rig.http.answer(kDeviceTokenUrl, 400, errorAnswer(c.error));
        rig.code.start();
        rig.next();
        rig.code.step();
        check(rig.code.status() == c.want && rig.logins.empty() && rig.code.userCode().empty(), (std::string(c.error) + ": ends it").c_str(),
            deviceCodeStatusName(rig.code.status()));
        check(logged(rig.lines, std::string("status 400, ") + std::to_string(errorAnswer(c.error).size()) + " bytes, " + c.error),
            (std::string(c.error) + ": logged with the status and length").c_str());
        size_t requests = rig.http.requests().size();
        rig.clock.advance(60000);
        rig.code.step();
        check(rig.http.requests().size() == requests, (std::string(c.error) + ": no more polls").c_str());
    }
}

void expiryByClock()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer(5, 60));
    rig.code.start();
    rig.code.step();
    rig.http.drop(kDeviceAuthorizeUrl);
    rig.http.answer(kDeviceTokenUrl, 400, errorAnswer("authorization_pending"));
    rig.clock.advance(30000);
    check(rig.code.expiresInMs() == 30000, "expiry: time left counts down");
    rig.clock.advance(30000);
    size_t requests = rig.http.requests().size();
    rig.code.step();
    check(rig.code.status() == DeviceCode::Status::Expired && rig.http.requests().size() == requests && rig.code.userCode().empty(),
        "expiry: expired by the clock, no poll sent");

    Rig noAnswer;
    noAnswer.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer(5, 60));
    noAnswer.code.start();
    noAnswer.code.step();
    noAnswer.http.drop(kDeviceAuthorizeUrl);
    for (int i = 0; i < 20 && noAnswer.code.running(); ++i)
        noAnswer.next();
    check(noAnswer.code.status() == DeviceCode::Status::Error || noAnswer.code.status() == DeviceCode::Status::Expired,
        "expiry: a network that never answers the poll ends it", deviceCodeStatusName(noAnswer.code.status()));
}

void clamps()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer(0, 5));
    rig.code.start();
    rig.code.step();
    check(rig.code.intervalMs() == 1000 && rig.code.expiresInMs() == 60000, "clamps: interval at least 1 s, lifetime at least 60 s");
    Rig high;
    high.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer(600, 999999));
    high.code.start();
    high.code.step();
    check(high.code.intervalMs() == 60000 && high.code.expiresInMs() == 3600000, "clamps: interval at most 60 s, lifetime at most an hour");
    Rig noInterval;
    noInterval.http.answer(kDeviceAuthorizeUrl, 200,
        "{\"device_code\":\"abc\",\"user_code\":\"ABC\",\"verification_uri\":\"https://spotify.com/pair\",\"expires_in\":600}");
    noInterval.code.start();
    noInterval.code.step();
    check(noInterval.code.status() == DeviceCode::Status::Waiting && noInterval.code.intervalMs() == 5000
            && noInterval.code.link() == "https://spotify.com/pair",
        "clamps: no interval is 5 s, no complete link is the url");
}

void refusedAuthorize()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 400, errorAnswer("invalid_client"));
    rig.code.start();
    rig.code.step();
    check(rig.code.status() == DeviceCode::Status::Error && rig.http.requests().size() == 1, "invalid_client: error, not tried again");
    check(logged(rig.lines, "authorize, status 400, " + std::to_string(errorAnswer("invalid_client").size()) + " bytes, invalid_client"), "invalid_client: logged by name");
    rig.clock.advance(60000);
    rig.code.step();
    check(rig.http.requests().size() == 1, "invalid_client: nothing more sent");

    Rig odd;
    odd.http.answer(kDeviceAuthorizeUrl, 400, "{\"error\":\"<script>bad</script>\"}");
    odd.code.start();
    odd.code.step();
    check(odd.code.status() == DeviceCode::Status::Error && logged(odd.lines, ", other") && !logged(odd.lines, "script"),
        "refused: an unknown error name is logged as other");
}

void networkFailures()
{
    Rig rig;
    rig.code.start();
    rig.code.step();
    check(rig.code.status() == DeviceCode::Status::Requesting && rig.code.nextAt() == rig.clock.monotonicMs() + 2000,
        "network: no answer backs off 2 s");
    rig.clock.advance(1000);
    rig.code.step();
    check(rig.http.requests().size() == 1, "network: nothing sent during the back-off");
    rig.next();
    rig.code.step();
    check(rig.code.nextAt() == rig.clock.monotonicMs() + 4000, "network: then 4 s");
    rig.http.answer(kDeviceAuthorizeUrl, 503, "busy");
    for (int i = 0; i < 2; ++i) {
        rig.next();
        rig.code.step();
    }
    check(rig.code.status() == DeviceCode::Status::Error && rig.http.requests().size() == 4, "network: gives up after four tries",
        std::to_string(rig.http.requests().size()));
    check(logged(rig.lines, "giving up after 4 tries"), "network: says so");

    Rig recovers;
    recovers.code.start();
    recovers.next();
    recovers.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer());
    recovers.code.step();
    check(recovers.code.status() == DeviceCode::Status::Waiting, "network: an answer after a failure carries on");
    recovers.http.answer(kDeviceTokenUrl, 429, "");
    recovers.next();
    recovers.code.step();
    check(recovers.code.status() == DeviceCode::Status::Waiting && recovers.code.nextAt() >= recovers.clock.monotonicMs() + 5000,
        "network: a 429 on the poll waits at least the interval");
    recovers.http.answer(kDeviceTokenUrl, 200, tokenAnswer());
    recovers.next();
    recovers.code.step();
    check(recovers.code.status() == DeviceCode::Status::Done && recovers.logins.size() == 1, "network: then the token");
}

void malformed()
{
    struct Case {
        const char* name;
        std::string body;
    };
    std::string pad(kMaxDeviceCodeAnswer, ' ');
    std::vector<Case> cases = {
        { "not JSON", "<html>hi</html>" },
        { "an array", "[1,2]" },
        { "no device code", "{\"user_code\":\"ABC\",\"verification_uri\":\"https://spotify.com/pair\",\"expires_in\":600}" },
        { "a code past 32 characters", authorizeAnswer().replace(authorizeAnswer().find(kUserCode), kUserCode.size(), std::string(33, 'A')) },
        { "a code with a space", authorizeAnswer().replace(authorizeAnswer().find(kUserCode), kUserCode.size(), "AB CD") },
        { "a plain http url", "{\"device_code\":\"abc\",\"user_code\":\"ABC\",\"verification_uri\":\"http://spotify.com/pair\",\"expires_in\":600}" },
        { "a plain http link", authorizeAnswer(5, 600, "http://spotify.com/pair?code=X") },
        { "a link with a quote", authorizeAnswer(5, 600, "https://spotify.com/pair?code=\\\"x") },
        { "a url past 256 bytes", authorizeAnswer(5, 600, "https://spotify.com/" + std::string(250, 'a')) },
        { "no lifetime", "{\"device_code\":\"abc\",\"user_code\":\"ABC\",\"verification_uri\":\"https://spotify.com/pair\"}" },
        { "a string interval", "{\"device_code\":\"abc\",\"user_code\":\"ABC\",\"verification_uri\":\"https://spotify.com/pair\",\"expires_in\":600,\"interval\":\"5\"}" },
        { "oversize", authorizeAnswer() + pad },
        { "too deep", "{\"a\":{\"b\":{\"c\":{\"d\":{\"e\":1}}}}}" },
    };
    for (auto& c : cases) {
        Rig rig;
        rig.http.answer(kDeviceAuthorizeUrl, 200, c.body);
        rig.code.start();
        rig.code.step();
        check(rig.code.status() == DeviceCode::Status::Error && rig.code.userCode().empty(), (std::string("malformed authorize: ") + c.name).c_str(),
            deviceCodeStatusName(rig.code.status()));
    }
    for (auto& body : { std::string("{\"token_type\":\"Bearer\"}"), std::string("{\"access_token\":\"has space\"}"),
             std::string("{\"access_token\":\"") + std::string(kMaxAccessToken + 1, 'x') + "\"}", std::string("nope"),
             "{\"access_token\":\"" + kToken + "\"}" + pad }) {
        Rig rig;
        rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer());
        rig.http.answer(kDeviceTokenUrl, 200, body);
        rig.code.start();
        rig.next();
        rig.code.step();
        check(rig.code.status() == DeviceCode::Status::Error && rig.logins.empty(), "malformed token: error, no login", body.substr(0, 40));
    }
}

void stopMidFlight()
{
    Rig rig;
    rig.http.answer(kDeviceAuthorizeUrl, 200, authorizeAnswer());
    rig.http.answer(kDeviceTokenUrl, 400, errorAnswer("authorization_pending"));
    rig.code.start();
    rig.next();
    rig.code.step();
    check(rig.code.status() == DeviceCode::Status::Waiting, "stop: waiting first");
    rig.code.stop();
    check(rig.code.status() == DeviceCode::Status::Idle && rig.code.userCode().empty() && rig.code.url().empty() && rig.code.link().empty()
            && rig.code.expiresInMs() == 0,
        "stop: idle with nothing to show");
    size_t requests = rig.http.requests().size();
    rig.clock.advance(60000);
    rig.code.step();
    check(rig.http.requests().size() == requests, "stop: no more polls");
    rig.code.start();
    rig.code.step();
    check(rig.code.status() == DeviceCode::Status::Waiting && rig.http.requests().back().url == kDeviceAuthorizeUrl,
        "stop: a start after it asks for a new code");
}

void logsCarryNoSecrets()
{
    std::string found;
    for (auto& line : allLines)
        for (auto& secret : { kUserCode, kSecret, kToken, kRefresh, kSecret.substr(0, 12), kToken.substr(0, 12) })
            if (line.find(secret) != std::string::npos)
                found = line;
    check(allLines.size() > 40 && found.empty(), "logs: no code, device code or token in any line", found);
}

} // namespace

int main()
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    happyPath();
    pollForm();
    pendingThenSuccess();
    slowDown();
    endings();
    expiryByClock();
    clamps();
    refusedAuthorize();
    networkFailures();
    malformed();
    stopMidFlight();
    logsCarryNoSecrets();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
