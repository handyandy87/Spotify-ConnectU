// The HTTP server's limits on fake sockets, then the whole pairing over loopback with real sockets:
// the phone's side browses with an mDNS query, asks getInfo, and posts addUser requests built
// offline by test/zeroconf-vectors.py, good and bad, against Pairing on its own thread.

#include "Base64.h"
#include "HttpServer.h"
#include "Pairing.h"
#include "check.h"
#include "console/ConsoleNet.h"
#include "fake/FakeClock.h"
#include "fake/FakeNet.h"
#include "fake/FakeRandom.h"
#include "fake/FakeStorage.h"
#include "vectors.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

using namespace App;

namespace {

class SteadyClock : public Clock {
public:
    uint64_t monotonicMs() const override
    {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    uint64_t unixMs() const override { return monotonicMs(); }
    void sleepMs(uint32_t ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
};

// A fake stream that copies what the server writes somewhere that outlives it, since the server
// drops a connection once it's answered.
class KeptStream : public FakeTcpStream {
public:
    explicit KeptStream(std::shared_ptr<std::string> out)
        : m_out(std::move(out))
    {
    }
    bool write(const uint8_t* data, size_t size) override
    {
        m_out->append(reinterpret_cast<const char*>(data), size);
        return FakeTcpStream::write(data, size);
    }

private:
    std::shared_ptr<std::string> m_out;
};

// What a fake connection got back, after the server ran a few steps on it.
std::string serve(HttpServer& server, FakeTcpListener& listener, FakeClock& clock, const std::string& request, uint64_t waitMs = 0)
{
    auto out = std::make_shared<std::string>();
    auto stream = std::make_unique<KeptStream>(out);
    stream->feed(request);
    listener.connect(std::move(stream));
    server.step(0);
    if (waitMs) {
        clock.advance(waitMs);
        server.step(0);
    }
    for (int i = 0; i < 3 && server.connections(); ++i)
        server.step(0);
    return *out;
}

int statusOf(const std::string& response)
{
    return response.size() > 12 ? atoi(response.c_str() + 9) : 0;
}

void testHttp()
{
    FakeTcpListener listener;
    FakeClock clock;
    HttpRequest seen;
    HttpServer::Limits limits;
    limits.maxHead = 512;
    limits.maxBody = 256;
    limits.maxConnections = 2;
    limits.timeoutMs = 1000;
    HttpServer server(listener, clock, [&](const HttpRequest& request) {
        seen = request;
        HttpResponse response;
        response.body = "{}";
        return response;
    }, limits);
    check(server.start(0), "listens");

    auto ok = serve(server, listener, clock, "GET /zc?action=getInfo&x=a%20b+c HTTP/1.1\r\nHost: wiiu\r\n\r\n");
    check(statusOf(ok) == 200 && ok.find("Content-Length: 2\r\n") != std::string::npos && ok.find("Connection: close") != std::string::npos,
        "a GET gets 200 and closes");
    check(seen.path == "/zc" && seen.params["action"] == "getInfo" && seen.params["x"] == "a b c" && seen.header("host") == "wiiu",
        "the path, the decoded query and the headers");
    serve(server, listener, clock,
        "POST /zc?action=x HTTP/1.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: 28\r\n\r\naction=addUser&blob=ab%2B%3D");
    check(seen.params["action"] == "addUser" && seen.params["blob"] == "ab+=", "a form body, which wins over the query");

    check(statusOf(serve(server, listener, clock, "POST /zc HTTP/1.1\r\n\r\n")) == 411, "a POST with no length gets 411");
    check(statusOf(serve(server, listener, clock, "POST /zc HTTP/1.1\r\nContent-Length: 257\r\n\r\n")) == 413, "a body over the limit gets 413");
    check(statusOf(serve(server, listener, clock, "GET /zc HTTP/1.1\r\nX: " + std::string(600, 'a') + "\r\n\r\n")) == 431,
        "a head over the limit gets 431");
    check(statusOf(serve(server, listener, clock, "GET /zc HTTP/1.1\r\nX: " + std::string(600, 'a'))) == 431,
        "a head over the limit with no end yet gets 431");
    check(statusOf(serve(server, listener, clock, "POST /zc HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n")) == 501, "a chunked body gets 501");
    check(statusOf(serve(server, listener, clock, "POST /zc HTTP/1.1\r\nContent-Length: 1x\r\n\r\n")) == 400, "a broken length gets 400");
    check(statusOf(serve(server, listener, clock, "GET zc HTTP/1.1\r\n\r\n")) == 400, "a target with no slash gets 400");
    check(statusOf(serve(server, listener, clock, "GET /zc SPDY/3\r\n\r\n")) == 400, "another protocol gets 400");
    check(statusOf(serve(server, listener, clock, "GET /zc?a=%G1 HTTP/1.1\r\n\r\n")) == 400, "a broken escape gets 400");
    check(statusOf(serve(server, listener, clock, "GET /zc?a=%4 HTTP/1.1\r\n\r\n")) == 400, "a cut escape gets 400");
    check(statusOf(serve(server, listener, clock, "POST /zc HTTP/1.1\r\nContent-Length: 2\r\n\r\nabc")) == 400, "more body than it said gets 400");
    check(statusOf(serve(server, listener, clock, "GET /zc HTTP/1.1\r\nHost: w", 1000)) == 408, "a request that stalls gets 408");

    // Two slow connections fill it; a third is turned away.
    auto thirdOut = std::make_shared<std::string>();
    auto a = std::make_unique<FakeTcpStream>();
    auto b = std::make_unique<FakeTcpStream>();
    auto c = std::make_unique<KeptStream>(thirdOut);
    a->feed("GET /zc HTTP/1.1\r\n");
    b->feed("GET /zc HTTP/1.1\r\n");
    listener.connect(std::move(a));
    listener.connect(std::move(b));
    listener.connect(std::move(c));
    server.step(0);
    server.step(0);
    server.step(0);
    check(server.connections() == 2 && statusOf(*thirdOut) == 503, "a connection past the limit gets 503");
    clock.advance(1000);
    server.step(0);
    check(server.connections() == 0 && server.stats().timedOut >= 3, "the slow ones time out");
    server.stop();

    FakeTcpListener perPeerListener;
    HttpServer::Limits peerLimits;
    peerLimits.maxConnections = 4;
    peerLimits.maxPerPeer = 1;
    HttpServer perPeer(perPeerListener, clock, [](const HttpRequest&) { return HttpResponse(); }, peerLimits);
    perPeer.start(0);
    auto fromA = std::make_unique<FakeTcpStream>();
    auto secondOut = std::make_shared<std::string>();
    auto fromA2 = std::make_unique<KeptStream>(secondOut);
    auto fromB = std::make_unique<FakeTcpStream>(Endpoint { "192.0.2.8", 1000 });
    fromA->feed("GET /zc HTTP/1.1\r\n");
    fromB->feed("GET /zc HTTP/1.1\r\n");
    perPeerListener.connect(std::move(fromA));
    perPeerListener.connect(std::move(fromA2));
    perPeerListener.connect(std::move(fromB));
    perPeer.step(0);
    perPeer.step(0);
    perPeer.step(0);
    check(perPeer.connections() == 2 && statusOf(*secondOut) == 503, "a second connection from one address gets 503 while another address still fits");
    perPeer.stop();
}

// A blocking client over loopback: sends the request and reads until the server closes.
std::string httpExchange(uint16_t port, const std::string& request)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    timeval wait { 3, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    sockaddr_in address { };
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::string response;
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
        send(fd, request.data(), request.size(), 0);
        char buffer[4096];
        ssize_t got;
        while ((got = recv(fd, buffer, sizeof(buffer), 0)) > 0)
            response.append(buffer, static_cast<size_t>(got));
    }
    close(fd);
    return response;
}

std::string bodyOf(const std::string& response)
{
    auto at = response.find("\r\n\r\n");
    return at == std::string::npos ? std::string() : response.substr(at + 4);
}

std::string formEscape(const std::string& text)
{
    static const char digits[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += digits[c >> 4];
            out += digits[c & 15];
        }
    }
    return out;
}

std::string addUser(uint16_t port, const std::string& form)
{
    return httpExchange(port, "POST /zc HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: "
            + std::to_string(form.size()) + "\r\n\r\n" + form);
}

std::string addUserForm(const std::string& user, const std::string& blob, const std::string& key)
{
    return "action=addUser&userName=" + formEscape(user) + "&blob=" + formEscape(blob) + "&clientKey=" + formEscape(key)
        + "&deviceName=" + formEscape("Test Phone");
}

void testLoopback(std::map<std::string, VectorSection>& vectors)
{
    auto& v = vectors["pair"];
    SteadyClock clock;
    FakeRandom random;
    FakeStorage storage;
    storage.write(kDeviceIdFile, v["device_id"] + "\n");
    StateMachine machine;
    ConsoleUdpSocket udp;
    ConsoleTcpListener listener;
    std::mutex lock;
    std::vector<std::string> lines;
    std::string text;
    std::string authData;
    uint32_t authType = 0;

    Pairing::Options options;
    options.deviceName = "Nintendo Wii U";
    options.address = "127.0.0.1";
    // A port of its own and no multicast, so it runs anywhere: its own packets come back to it.
    options.mdnsPort = static_cast<uint16_t>(42000 + getpid() % 1000);
    options.mdnsGroup = "127.0.0.1";
    options.privateKey = fromHex(v["device_private"]);
    Pairing::Callbacks callbacks;
    callbacks.pairingText = [&](const std::string& line) {
        std::lock_guard<std::mutex> locker(lock);
        text = line;
    };
    callbacks.login = [&](LoginMaterial& login) {
        std::lock_guard<std::mutex> locker(lock);
        authData = toHex(login.authData);
        authType = login.authType;
    };
    callbacks.log = [&](const std::string& line) {
        std::lock_guard<std::mutex> locker(lock);
        lines.push_back(line);
    };
    Pairing pairing(udp, listener, clock, random, storage, machine, options, callbacks);
    check(pairing.start(), "pairing starts");
    check(machine.state() == State::Pairing, "Unpaired to Pairing on start");
    uint16_t httpPort = pairing.httpPort();

    std::atomic<bool> running { true };
    std::thread worker([&] {
        while (running)
            pairing.step(40);
    });

    // Browse: a query from an ordinary port is a legacy one, answered straight back.
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    timeval wait { 0, 200000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    sockaddr_in to { };
    to.sin_family = AF_INET;
    to.sin_port = htons(options.mdnsPort);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Dns::Message query;
    query.id = 0x4242;
    query.questions.push_back({ "_spotify-connect._tcp.local", Dns::PTR, Dns::kClassIn, false });
    auto wire = Dns::write(query);
    Dns::Message answer;
    bool answered = false;
    for (int i = 0; i < 25 && !answered; ++i) {
        sendto(fd, wire.data(), wire.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        uint8_t buffer[1500];
        ssize_t got = recv(fd, buffer, sizeof(buffer), 0);
        answered = got > 0 && Dns::parse(buffer, static_cast<size_t>(got), answer) && answer.id == 0x4242;
    }
    close(fd);
    uint16_t srvPort = 0;
    std::string cpath;
    for (const auto& r : answer.additionals) {
        if (r.type == Dns::SRV)
            srvPort = r.port;
        if (r.type == Dns::TXT) {
            for (const auto& t : r.text) {
                if (t.rfind("CPath=", 0) == 0)
                    cpath = t.substr(6);
            }
        }
    }
    check(answered && answer.answers.size() == 1 && answer.answers[0].target == "Nintendo Wii U._spotify-connect._tcp.local",
        "the mDNS query over loopback finds \"Nintendo Wii U\"");
    check(srvPort == httpPort && cpath == "/zc", "SRV has the server's port and TXT the path",
        std::to_string(srvPort) + " " + cpath);

    auto info = httpExchange(httpPort, "GET /zc?action=getInfo HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    auto json = bodyOf(info);
    check(statusOf(info) == 200 && json.find("\"status\":101") != std::string::npos
            && json.find("\"publicKey\":\"" + v["device_public_b64"] + "\"") != std::string::npos
            && json.find("\"deviceID\":\"" + v["device_id"] + "\"") != std::string::npos
            && json.find("\"remoteName\":\"Nintendo Wii U\"") != std::string::npos && json.find("\"activeUser\":\"\"") != std::string::npos,
        "getInfo has the status, the vector's public key, the device id, the name and no user");

    check(statusOf(addUser(httpPort, "action=addUser")) == 400, "a bare addUser gets 400");
    {
        std::lock_guard<std::mutex> locker(lock);
        check(text.find("didn't work") == std::string::npos, "and the pairing screen doesn't say it didn't work");
    }

    std::vector<uint8_t> blob;
    base64Decode(v["blob_b64"], blob);
    auto flipped = blob;
    flipped[30] ^= 4;
    auto bad = addUser(httpPort, addUserForm(v["user"], base64Encode(flipped.data(), flipped.size()), v["client_key_b64"]));
    check(bodyOf(bad) == "{\"status\":102,\"spotifyError\":1,\"statusString\":\"ERROR-MAC\"}", "a bad HMAC gets 102 ERROR-MAC", bodyOf(bad));
    {
        std::lock_guard<std::mutex> locker(lock);
        check(machine.state() == State::Pairing && text.find("didn't work") != std::string::npos, "and it stays Pairing, saying so");
    }
    std::vector<uint8_t> shortBlob(blob.begin(), blob.begin() + 30);
    check(statusOf(addUser(httpPort, addUserForm(v["user"], base64Encode(shortBlob.data(), shortBlob.size()), v["client_key_b64"]))) == 400,
        "a short blob gets 400");
    std::vector<uint8_t> bigKey(128, 0x5a);
    check(statusOf(addUser(httpPort, addUserForm(v["user"], v["blob_b64"], base64Encode(bigKey.data(), bigKey.size())))) == 400,
        "a 128-byte client key gets 400");
    check(statusOf(addUser(httpPort, "action=addUser&userName=x&blob=" + formEscape(v["blob_b64"]))) == 400, "no clientKey gets 400");
    check(statusOf(addUser(httpPort, "action=addUser&blob=" + formEscape(v["blob_b64"]) + "&clientKey=" + formEscape(v["client_key_b64"])))
            == 400,
        "no userName gets 400");
    check(statusOf(addUser(httpPort, addUserForm(v["user"], std::string(20000, 'A'), v["client_key_b64"]))) == 413, "an oversize body gets 413");
    check(statusOf(httpExchange(httpPort, "GET /other?action=getInfo HTTP/1.1\r\n\r\n")) == 404, "another path gets 404");
    check(statusOf(httpExchange(httpPort, "GET /zc?action=addUser HTTP/1.1\r\n\r\n")) == 404, "addUser as a GET gets 404");
    check(statusOf(httpExchange(httpPort, "GET /zc HTTP/1.1\r\n\r\n")) == 400, "no action gets 400");

    // The form the way some clients send it: base64's + left bare, which decodes to a space.
    std::string bare = "action=addUser&userName=" + formEscape(v["user"]) + "&blob=" + v["blob_b64"] + "&clientKey=" + v["client_key_b64"];
    auto good = addUser(httpPort, bare);
    check(bodyOf(good) == "{\"status\":101,\"spotifyError\":0,\"statusString\":\"OK\"}", "the vector's addUser gets 101 OK", bodyOf(good));
    {
        std::lock_guard<std::mutex> locker(lock);
        check(authData == v["auth_data"] && authType == 1, "the login callback has the vector's auth data and type",
            std::to_string(authData.size() / 2) + " bytes");
        check(machine.state() == State::Connecting && text == "Signing in", "Pairing to Connecting, and the screen says so");
    }
    check(statusOf(addUser(httpPort, addUserForm(v["user"], v["blob_b64"], v["client_key_b64"]))) == 400, "the same request again gets 400");
    auto after = bodyOf(httpExchange(httpPort, "GET /zc?action=getInfo HTTP/1.1\r\n\r\n"));
    check(after.find("\"activeUser\":\"" + v["user"] + "\"") != std::string::npos, "getInfo shows the active user");

    running = false;
    worker.join();
    pairing.stop();
    check(machine.state() == State::Connecting, "stopping after a login leaves the state alone");

    // Nothing the log got carries a field's value.
    bool clean = true;
    for (const auto& line : lines) {
        for (const char* secret : { "blob_b64", "client_key_b64", "auth_data", "inner_b64" }) {
            if (line.find(v[secret].substr(0, 16)) != std::string::npos)
                clean = false;
        }
        if (line.find(v["user"]) != std::string::npos)
            clean = false;
    }
    check(clean && lines.size() > 10, "the log has lengths only", std::to_string(lines.size()) + " lines");
    for (const auto& line : lines) {
        if (line.find("addUser") != std::string::npos && line.find("ok,") != std::string::npos)
            printf("LOG %s\n", line.c_str());
    }
}

// A device id the card won't take still pairs, and the log says so. One it takes says nothing.
void testUnsavedDeviceId()
{
    for (bool fail : { false, true }) {
        FakeClock clock;
        FakeRandom random;
        FakeStorage storage;
        storage.write(kDeviceIdFile, "not an id\n");
        storage.setFailWrites(fail);
        StateMachine machine;
        FakeUdpSocket udp;
        FakeTcpListener listener;
        Pairing::Options options;
        options.deviceName = "Nintendo Wii U";
        options.address = "127.0.0.1";
        int said = 0;
        Pairing::Callbacks callbacks;
        callbacks.log = [&](const std::string& line) { said += line.find("couldn't save the device id") != std::string::npos; };
        Pairing pairing(udp, listener, clock, random, storage, machine, options, callbacks);
        check(pairing.start() && pairing.deviceId().size() == 40 && said == (fail ? 1 : 0),
            fail ? "an unsaved device id is logged and pairing starts" : "a saved device id logs nothing");
        pairing.stop();
    }
}

} // namespace

int main()
{
    auto vectors = loadVectors();
    check(vectors.count("pair"), "vectors read");
    testHttp();
    testLoopback(vectors);
    testUnsavedDeviceId();
    printf("%d failed\n", failures);
    return failures ? 1 : 0;
}
