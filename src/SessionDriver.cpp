#include "SessionDriver.h"

#include "AppName.h"
#include "Config.h"
#include "ClientId.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>
#include <utility>

namespace App {

using Biscotti::Connect::Command;
using Biscotti::Connect::CommandRequest;
using Biscotti::Connect::Snapshot;
using Biscotti::Connect::eventFor;

namespace {

// The reason class for a command the device turned down: offline while it isn't signed in to
// connect-state, no-device for a transfer or a player command while another device has the music,
// not-playable for something from the page that wouldn't start, unknown for the rest.
const char* failureReason(Biscotti::Connect::Command command, const ConnectDevice& device)
{
    using Biscotti::Connect::Command;
    if (device.status() != ConnectDevice::Status::Ready)
        return "offline";
    switch (command) {
    case Command::Transfer: return "no-device";
    case Command::PlayContext:
    case Command::AddToQueue:
    case Command::PlayNext:
    case Command::PlayQueued: return "not-playable";
    case Command::Like:
    case Command::SleepTimer: return "unknown";
    default: return device.state().active ? "unknown" : "no-device";
    }
}

// How often the page hears the position while a track plays.
constexpr uint64_t kPositionEveryMs = 1000;

bool signedInState(State state)
{
    return state == State::Idle || state == State::Playing || state == State::Paused;
}

// One <name>value</name> from the access point's product info, empty when it isn't there.
std::string productField(const std::string& info, const std::string& name)
{
    std::string open = "<" + name + ">";
    size_t start = info.find(open);
    if (start == std::string::npos)
        return { };
    start += open.size();
    size_t end = info.find("</" + name + ">", start);
    if (end == std::string::npos || end - start > 64)
        return { };
    return info.substr(start, end - start);
}

// The page's word for a device type from connect.proto's enum.
const char* deviceKind(uint32_t type)
{
    switch (type) {
    case 1: return "computer";
    case 2: return "tablet";
    case 3: return "smartphone";
    case 4: return "speaker";
    case 5: return "screen";
    case 6: return "speaker";
    case 7: return "screen";
    case 8: return "speaker";
    case 9: return "console";
    case 10: return "screen";
    case 11: return "speaker";
    case 12: return "car";
    case 13: return "watch";
    case 14: return "computer";
    default: return "unknown";
    }
}

// Puts cancel on every request, so a job on another row ends its request when the driver stops.
class CancelableHttp : public HttpClient {
public:
    CancelableHttp(HttpClient& inner, const std::atomic<bool>& cancel)
        : m_inner(inner)
        , m_cancel(cancel)
    {
    }
    bool perform(const HttpClientRequest& request, HttpClientResponse& response) override
    {
        HttpClientRequest copy = request;
        copy.cancel = &m_cancel;
        return m_inner.perform(copy, response);
    }

private:
    HttpClient& m_inner;
    const std::atomic<bool>& m_cancel;
};

} // namespace

// Flags the jobs on other rows share with the driver, and the catalog row's answers until
// takeEvents picks them up. A job holds a Hold, so its flag clears when the job ends or when the
// executor drops it unrun, and never touches the driver to do it.
struct SessionDriver::Off {
    std::atomic<bool> catalogBusy { false };
    std::atomic<bool> pairBusy { false };
    std::atomic<bool> cancel { false };
    std::mutex lock;
    std::vector<Biscotti::Connect::Event> answers;
    // Moves on when the account goes, so an answer asked for before it is an error. Under lock.
    uint32_t account { 0 };
    // What those jobs send their requests through.
    std::unique_ptr<HttpClient> catalogHttp;
    std::unique_ptr<HttpClient> pairHttp;
};

namespace {

template <class T>
struct Hold {
    Hold(std::shared_ptr<T> shared, std::atomic<bool> T::*member)
        : owner(std::move(shared))
        , flag(member)
    {
    }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    ~Hold() { (owner.get()->*flag).store(false); }

    std::shared_ptr<T> owner;
    std::atomic<bool> T::*flag;
};

std::string catalogErrorJson(uint32_t id, const std::string& kind)
{
    std::string json = "{\"id\":" + std::to_string(id) + ",\"kind\":";
    jsonAppendString(json, kind);
    json += ",\"ok\":false,\"status\":0,\"error\":\"Not connected to Spotify\",\"unavailable\":false,\"data\":null}";
    return json;
}

} // namespace

// What the catalog row works with. Only that row touches it after it is made, and a job brings the
// session's side of things with it as a Context.
struct SessionDriver::CatalogSide {
    struct Context {
        std::string country;
        CatalogItem playing;
        std::string userName;
        std::vector<uint8_t> credential;
    };

    CatalogSide(HttpClient& http, Clock& clock, const std::string& clientId, const std::string& deviceId, Catalog::Hooks hooks,
        std::function<void(const std::string&)> log)
        : tokens(http, clock, clientId, deviceId)
        , resolver(http)
        , spclient(http, resolver, [this](std::string& out, bool force) { return tokens.token(out, force); })
    {
        tokens.setLog(log);
        resolver.setLog(log);
        spclient.setLog(log);
        hooks.userName = [this] { return tokens.userName(); };
        hooks.country = [this] { return context.country; };
        hooks.nowPlaying = [this] { return context.playing; };
        catalog = std::make_unique<Catalog>(spclient, clock, hooks);
    }

    ~CatalogSide()
    {
        tokens.clear();
        if (!given.empty())
            memset(given.data(), 0, given.size());
    }

    std::string run(uint32_t id, const Biscotti::Connect::CatalogRequest& request, Context next)
    {
        if (next.userName != givenUser || next.credential != given) {
            tokens.setCredential(next.userName, next.credential);
            givenUser = next.userName;
            given = next.credential;
        }
        if (!next.credential.empty())
            memset(next.credential.data(), 0, next.credential.size());
        context.country = std::move(next.country);
        context.playing = std::move(next.playing);
        return catalog->run(id, request);
    }

    TokenProvider tokens;
    ServiceResolver resolver;
    Spclient spclient;
    Context context;
    std::string givenUser;
    std::vector<uint8_t> given;
    std::unique_ptr<Catalog> catalog;
};

SessionDriver::SessionDriver(Parts parts, Options options, std::function<void(const std::string&)> log)
    : m_parts(parts)
    , m_options(std::move(options))
    , m_log(std::move(log))
    , m_store(parts.storage, m_options.persist)
    , m_off(std::make_shared<Off>())
{
    if (parts.catalogHttp)
        m_off->catalogHttp = std::make_unique<CancelableHttp>(*parts.catalogHttp, m_off->cancel);
    m_off->pairHttp = std::make_unique<CancelableHttp>(parts.http, m_off->cancel);
    m_snapshot.deviceName = kDeviceName;
    m_snapshot.settings = m_options.settings;
    m_snapshot.settings.lyrics = m_options.lyrics;
    m_machine.setObserver([this](State from, State to, Event event) {
        this->log(std::string("state ") + stateName(from) + " to " + stateName(to) + " on " + eventName(event));
        std::lock_guard<std::mutex> locker(m_lock);
        m_snapshot.state = stateName(to);
        m_playback = m_snapshot.state;
        m_events.push_back(eventFor("state", m_snapshot));
    });
}

SessionDriver::~SessionDriver()
{
    stopNetwork();
}

bool SessionDriver::catalogOffThread() const
{
    return m_options.catalogThread && m_parts.executor && m_parts.catalogHttp;
}

// Waits for the catalog row's request and the pairing code's, which cancel ends.
void SessionDriver::waitOffThread()
{
    m_off->cancel = true;
    auto started = std::chrono::steady_clock::now();
    bool waited = false;
    while (m_off->catalogBusy || m_off->pairBusy) {
        waited = true;
        if (std::chrono::steady_clock::now() - started > std::chrono::milliseconds(m_options.offThreadWaitMs)) {
            log("driver: a request on another thread is still out after " + std::to_string(m_options.offThreadWaitMs / 1000) + " s, going on without it");
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (waited)
        log("driver: the requests on other threads ended");
}

void SessionDriver::log(const std::string& line)
{
    if (m_log)
        m_log(line);
}

void SessionDriver::setText(const std::string& pairingText, const std::string& error, int64_t retryInMs)
{
    std::lock_guard<std::mutex> locker(m_lock);
    if (m_snapshot.pairingText != pairingText) {
        m_snapshot.pairingText = pairingText;
        m_events.push_back(eventFor("pairing", m_snapshot));
    }
    if (m_snapshot.error != error || m_snapshot.retryInMs != retryInMs) {
        m_snapshot.error = error;
        m_snapshot.retryInMs = retryInMs;
        m_events.push_back(eventFor("error", m_snapshot));
    }
}

void SessionDriver::startNetwork()
{
    m_off->cancel = false;
    Pairing::Callbacks pairingCallbacks;
    pairingCallbacks.pairingText = [this](const std::string& text) {
        std::lock_guard<std::mutex> locker(m_lock);
        m_snapshot.pairingText = m_pairingNote.empty() ? text : m_pairingNote;
        m_events.push_back(eventFor("pairing", m_snapshot));
    };
    pairingCallbacks.login = [this](LoginMaterial& login) { onLogin(login); };
    pairingCallbacks.log = m_log;
    m_pairing = std::make_unique<Pairing>(m_parts.udp, m_parts.listener, m_parts.clock, m_parts.random, m_parts.storage, m_machine,
        m_options.pairing, pairingCallbacks);
    bool paired = m_pairing->start();
    if (!paired)
        log("driver: the pairing server didn't start, so only a stored credential can sign in");
    makeSession();

    m_startedAt = m_parts.clock.monotonicMs();
    if (m_store.load(m_storedLogin)) {
        log("driver: a stored credential, signing in once mDNS has its name or after " + std::to_string(kSignInGraceMs / 1000) + " s");
        m_machine.handle(Event::CredentialReceived);
        setText("Signing in", "");
    } else if (m_store.persist())
        log("driver: no stored credential, waiting for a phone");
    else
        log("driver: persistent login is off, waiting for a phone");
}

void SessionDriver::signInStored()
{
    if (m_storedLogin.authData.empty() || !m_session)
        return;
    uint64_t waited = m_parts.clock.monotonicMs() - m_startedAt;
    bool findable = !m_pairing || m_pairing->findable();
    if (!findable && waited < kSignInGraceMs)
        return;
    log("driver: signing in from the stored credential, " + std::to_string(m_storedLogin.authData.size()) + " bytes, "
        + std::to_string(waited) + " ms after the start, " + (findable ? "mDNS has its name" : "mDNS still probing"));
    LoginMaterial login = std::move(m_storedLogin);
    m_storedLogin.wipe();
    m_session->signIn(login);
}

void SessionDriver::watchLink()
{
    uint64_t now = m_parts.clock.monotonicMs();
    const MdnsResponder* mdns = m_pairing ? m_pairing->responder() : nullptr;
    if (mdns && !signedInState(m_machine.state()) && now >= m_mdnsStatsAt) {
        if (m_mdnsStatsAt) {
            const auto& s = mdns->stats();
            log("mdns so far: " + std::to_string(s.datagrams) + " datagrams, " + std::to_string(s.responses) + " responses, "
                + std::to_string(s.queries) + " queries, " + std::to_string(s.answered) + " answered, " + std::to_string(s.announcements)
                + " announcements");
        }
        m_mdnsStatsAt = now + kMdnsStatsMs;
    }
    if (!m_options.address || !m_pairing)
        return;
    if (now < m_addressCheckAt)
        return;
    m_addressCheckAt = now + kAddressCheckMs;
    std::string address = m_options.address();
    if (!address.empty() && address != "0.0.0.0")
        m_pairing->setAddress(address);
}

void SessionDriver::makeSession()
{
    m_session.reset();
    ApSession::Options sessionOptions = m_options.session;
    sessionOptions.executor = m_parts.executor;
    sessionOptions.deviceId = m_pairing->deviceId().empty() ? loadDeviceId(m_parts.storage, m_parts.random) : m_pairing->deviceId();
    m_deviceId = sessionOptions.deviceId;
    ApSession::Callbacks sessionCallbacks;
    sessionCallbacks.status = [this](ApSession::Status status) { onStatus(status); };
    sessionCallbacks.credential = [this](const LoginMaterial& login) {
        m_credential.userName = login.userName;
        m_credential.authType = login.authType;
        m_credential.authData = login.authData;
        bool failed = false;
        if (!m_store.persist())
            log("driver: persistent login is off, so the credential stays in memory");
        else if (m_store.save(login))
            log("driver: credential stored, " + std::to_string(login.authData.size()) + " bytes");
        else {
            log("driver: the credential couldn't be stored");
            failed = true;
        }
        setLoginSaveFailed(failed);
    };
    sessionCallbacks.packet = [this](uint8_t cmd, const std::vector<uint8_t>& payload) {
        if (m_parts.player)
            m_parts.player->packet(cmd, payload);
    };
    sessionCallbacks.log = m_log;
    m_session = std::make_unique<ApSession>(m_parts.connector, m_parts.http, m_parts.clock, m_parts.random, sessionOptions,
        sessionCallbacks);
}

void SessionDriver::onLogin(LoginMaterial& login)
{
    State state = m_machine.state();
    if (state == State::Error) {
        m_machine.handle(Event::PairingStarted);
        m_machine.handle(Event::CredentialReceived);
    } else if (signedInState(state)) {
        // Another phone handed over its account: this one signs out and that one signs in.
        m_quietSince = 0;
        setReconnecting(false, "another account");
        m_machine.handle(Event::Disconnected);
    }
    if (m_device)
        m_device->stop();
    resetCatalog();
    m_pairingNote.clear();
    m_credential.wipe();
    m_storedLogin.wipe();
    m_signedInAgain = false;
    log("driver: a phone handed over a login, signing in");
    setText("Signing in", "");
    if (m_session)
        m_session->signIn(login);
}

void SessionDriver::onStatus(ApSession::Status status)
{
    switch (status) {
    case ApSession::Status::Idle:
        break;
    case ApSession::Status::Connecting:
        if (signedInState(m_machine.state()) && m_device) {
            // The dealer, the device list entry and the player don't need the access point to stay,
            // so the page keeps its view and the session signs in again behind it.
            if (!m_quietSince) {
                m_quietSince = std::max<uint64_t>(1, m_parts.clock.monotonicMs());
                log("driver: the access point dropped, reconnecting quietly for up to " + std::to_string(kQuietReconnectMs / 1000)
                    + " s");
            }
            setReconnecting(true, "the access point");
            break;
        }
        if (m_machine.state() == State::Error)
            m_machine.handle(Event::Retried);
        else if (m_machine.state() != State::Connecting)
            m_machine.handle(Event::Disconnected);
        setText("Signing in", "");
        break;
    case ApSession::Status::Ready:
        if (m_quietSince) {
            log("driver: the access point is back after " + std::to_string(m_parts.clock.monotonicMs() - m_quietSince)
                + " ms, the page never left");
            m_quietSince = 0;
        }
        if (!connectOn()) {
            m_machine.handle(Event::Connected);
            setText("", "");
        } else if (m_device && m_device->status() == ConnectDevice::Status::Ready)
            syncDevice();
        else
            startDevice();
        break;
    case ApSession::Status::Waiting: {
        if (m_quietSince) {
            log("driver: no access point answered, still reconnecting quietly");
            break;
        }
        m_machine.handle(Event::Failed);
        uint64_t now = m_parts.clock.monotonicMs();
        int64_t waitMs = m_session->retryAt() > now ? static_cast<int64_t>(m_session->retryAt() - now) : 0;
        setText("", "Can't reach the service.", waitMs);
        break;
    }
    case ApSession::Status::Failed: {
        if (m_quietSince) {
            log("driver: the stored credential was refused while reconnecting quietly");
            m_quietSince = 0;
            setReconnecting(false, "a refused credential");
        }
        uint32_t code = m_session->refusal();
        std::string reason = code == kUpgradeRequired ? "The service says this app is too old." : apErrorText(code);
        m_machine.handle(Event::Failed);
        if (code != kUpgradeRequired && apErrorAction(code) == LoginFailureAction::Repair) {
            m_store.forget();
            log("driver: login refused, stored credential forgotten, pairing again");
            m_machine.handle(Event::PairingStarted);
            setText(reason + " Choose " + m_options.pairing.deviceName + " in Spotify on your phone.", reason);
        } else {
            log("driver: login refused, staying in error");
            setText("", reason);
        }
        break;
    }
    }
}

bool SessionDriver::connectOn() const
{
    return m_options.connect && m_parts.tls && m_parts.player;
}

void SessionDriver::startDevice()
{
    if (m_credential.authData.empty()) {
        log("driver: no credential from the welcome, so no Connect device");
        m_machine.handle(Event::Connected);
        setText("", "");
        return;
    }
    if (!m_device) {
        ConnectDevice::Options options;
        options.deviceName = m_options.pairing.deviceName;
        options.deviceId = m_deviceId;
        options.clientId = kKeymasterClientId;
        options.softwareVersion = m_options.softwareVersion;
        options.gzipPushes = m_options.gzipPushes;
        options.updateContext = m_options.updateContext;
        options.videoShape = m_options.videoShape;
        options.videoTypes = m_options.videoTypes;
        ConnectDevice::Callbacks callbacks;
        callbacks.changed = [this] { m_deviceChanged = true; };
        callbacks.refused = [this] { m_deviceRefused = true; };
        callbacks.loggedOut = [this] { m_signedOut = true; };
        callbacks.ownCommandFailed = [this](const char* reason) { commandFailed(m_ownCommand, reason, "failed after it was taken", m_ownUri); };
        callbacks.transferFailed = [this](const char* reason) { commandFailed(Command::Transfer, reason, "never arrived", std::string()); };
        callbacks.log = m_log;
        m_device = std::make_unique<ConnectDevice>(
            ConnectDevice::Parts { m_parts.http, *m_parts.tls, m_parts.clock, m_parts.random, *m_parts.player }, options, callbacks);
        // The other devices' names from the last run, so a cluster that leaves a name out shows it
        // from the first update on.
        std::string known;
        if (m_parts.storage.read(kKnownDevicesFile, known))
            m_device->loadKnownDevices(m_credential.userName, known);
        PlayerLink link;
        link.spclient = &m_device->spclient();
        link.send = [this](uint8_t cmd, const std::vector<uint8_t>& payload) { return m_session && m_session->send(cmd, payload); };
        link.country = [this] { return m_session ? m_session->country() : std::string(); };
        link.catalogue = [this] { return m_session ? productField(m_session->productInfo(), "catalogue") : std::string(); };
        m_parts.player->link(link);
        makeCatalog();
        if (m_catalogSide)
            log("catalog: on its own thread, CONNECT_CATALOG_THREAD=0 puts it back on the network thread");
        else {
            if (m_options.catalogThread)
                log("catalog: on the network thread, no catalog thread or client");
            else
                log("catalog: on the network thread, CONNECT_CATALOG_THREAD=0");
        }
        if (m_options.lyrics)
            m_lyrics = std::make_unique<LyricsSource>(m_device->spclient(), m_parts.clock, m_log);
        if (m_options.video) {
            Spclient& spclient = m_device->spclient();
            m_video = std::make_unique<VideoSource>([&spclient](const std::string& uri) { return spclient.extendedMetadata({ uri }); },
                m_options.videoPlayable, m_log, m_options.videoShape);
        }
    }
    if (m_device->status() == ConnectDevice::Status::Idle || m_device->status() == ConnectDevice::Status::Refused)
        m_device->start(m_credential.userName, m_credential.authData);
}

void SessionDriver::makeCatalog()
{
    Catalog::Hooks hooks;
    hooks.log = m_log;
    hooks.webApi = m_options.webApi;
    if (catalogOffThread()) {
        auto off = m_off;
        hooks.cancelled = [off] { return off->cancel.load(); };
        m_catalogSide = std::make_shared<CatalogSide>(*m_off->catalogHttp, m_parts.clock, kKeymasterClientId, m_deviceId, hooks, m_log);
    } else {
        hooks.userName = [this] { return m_device ? m_device->userName() : std::string(); };
        hooks.country = [this] { return m_session ? m_session->country() : std::string(); };
        hooks.nowPlaying = [this] { return nowPlaying(); };
        m_catalog = std::make_unique<Catalog>(m_device->spclient(), m_parts.clock, hooks);
    }
}

// A new catalog with nothing cached for the next account. A request still out on the catalog row
// keeps the old one and answers with an error, and so does an answer that came back but the page
// hasn't taken yet.
void SessionDriver::resetCatalog()
{
    if (!m_catalog && !m_catalogSide)
        return;
    {
        std::lock_guard<std::mutex> locker(m_off->lock);
        ++m_off->account;
        for (auto& answer : m_off->answers) {
            JsonValue old;
            if (answer.type == "catalog" && parseJson(answer.json, old))
                answer.json = catalogErrorJson(static_cast<uint32_t>(old["id"].integer(0)), old["kind"].string());
        }
    }
    m_catalog.reset();
    m_catalogSide.reset();
    makeCatalog();
    log("catalog: emptied for the next account");
}

void SessionDriver::onDeviceRefused()
{
    if (!m_signedInAgain && !m_credential.authData.empty() && m_session) {
        m_signedInAgain = true;
        log("driver: login5 refused the credential, signing in on the access point again");
        LoginMaterial again;
        again.userName = m_credential.userName;
        again.authType = m_credential.authType;
        again.authData = m_credential.authData;
        m_session->signIn(again);
        return;
    }
    log("driver: login5 refused the credential again, forgetting it and pairing again");
    m_signedInAgain = false;
    m_quietSince = 0;
    setReconnecting(false, "");
    m_device->stop();
    m_credential.wipe();
    if (m_session)
        m_session->close();
    m_store.forget();
    m_machine.handle(Event::Failed);
    m_machine.handle(Event::PairingStarted);
    std::string reason = "Spotify didn't take the sign-in.";
    setText(reason + " Choose " + m_options.pairing.deviceName + " in Spotify on your phone.", reason);
}

void SessionDriver::syncDevice()
{
    bool apReady = m_session && m_session->status() == ApSession::Status::Ready;
    State state = m_machine.state();
    bool dealerBack = m_device->status() == ConnectDevice::Status::Ready;
    if (signedInState(state))
        setReconnecting(m_quietSince || !dealerBack, m_quietSince ? "the access point" : "the dealer");
    if (!dealerBack) {
        publishDevice(false);
        return;
    }
    m_signedInAgain = false;
    if (state == State::Connecting && apReady) {
        m_machine.handle(Event::Connected);
        setText("", "");
        state = m_machine.state();
    }
    if (state == State::Idle || state == State::Playing || state == State::Paused) {
        const PlayerState& player = m_device->state();
        State want = !player.active || !player.playing ? State::Idle : player.paused ? State::Paused : State::Playing;
        if (want != state) {
            if (want == State::Idle)
                m_machine.handle(Event::Stopped);
            else if (state == State::Idle) {
                m_machine.handle(Event::PlayRequested);
                if (want == State::Paused)
                    m_machine.handle(Event::Paused);
            } else
                m_machine.handle(want == State::Paused ? Event::Paused : Event::Resumed);
        }
    }
    uint64_t now = m_parts.clock.monotonicMs();
    bool tick = m_machine.state() == State::Playing && now >= m_positionAt + kPositionEveryMs;
    if (tick)
        m_positionAt = now;
    publishDevice(tick);
}

void SessionDriver::publishDevice(bool positionTick)
{
    if (!m_deviceChanged && !positionTick)
        return;
    bool changed = m_deviceChanged;
    m_deviceChanged = false;
    // Written only when a name or type changed, which a device rename or a new device does.
    if (changed && m_device->takeKnownDevicesChanged() && !m_parts.storage.write(kKnownDevicesFile, m_device->knownDevicesText()))
        log("driver: " + std::string(kKnownDevicesFile) + " wasn't written, the device names last until the app closes");
    Snapshot next;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        next = m_snapshot;
    }
    const PlayerState& player = m_device->state();
    auto toTrack = [this](const ContextTrack& from) {
        Biscotti::Connect::Track track;
        track.id = from.uri;
        track.uid = from.uid;
        track.provider = from.provider;
        track.kind = from.uri.compare(0, 16, "spotify:episode:") == 0 ? "episode" : "track";
        if (const TrackInfo* info = m_device->trackInfo(from.uri)) {
            track.title = info->name;
            track.artist = info->artists;
            track.album = info->album;
            track.artistUri = info->artistUri;
            track.albumUri = info->albumUri;
            track.artUrl = info->artUrl;
            track.thumbUrl = info->thumbUrl;
            track.durationMs = info->durationMs;
            track.show = info->show;
        }
        return track;
    };
    next.positionMs = m_device->position();
    // The page's own names for a track being skipped and for waiting on audio. A player stopped on a
    // failure stays paused, with the reason in error.
    std::string shown = stateName(m_machine.state());
    if (!m_device->notice().empty() && m_machine.state() == State::Playing)
        shown = "unavailable";
    else if (m_machine.state() == State::Playing && player.buffering)
        shown = "buffering";
    std::string playback = shown;
    if (m_reconnecting && signedInState(m_machine.state()))
        shown = "reconnecting";
    next.state = shown;
    next.playback = playback;
    if (!m_device->notice().empty())
        next.error = m_device->notice();
    else if (!m_noticeShown.empty() && next.error == m_noticeShown)
        next.error.clear();
    m_noticeShown = m_device->notice();
    if (changed) {
        next.hasTrack = player.active && !player.track.uri.empty();
        next.track = next.hasTrack ? toTrack(player.track) : Biscotti::Connect::Track();
        next.track.provider.clear();
        if (next.hasTrack) {
            if (const TrackInfo* info = m_device->trackInfo(player.track.uri))
                next.track.description = info->description;
        }
        next.queue.clear();
        next.queueAt = -1;
        if (next.hasTrack) {
            auto window = m_device->window();
            // The window is the previous ones, the playing one, then the next ones.
            size_t before = std::min(player.prevTracks.size(), kWindowBefore);
            for (size_t i = 0; i < window.size(); ++i) {
                next.queue.push_back(toTrack(window[i]));
                if (i == before) {
                    next.queueAt = static_cast<int>(i);
                    next.queue.back().provider.clear();
                }
            }
        }
        next.shuffle = player.shuffle;
        next.repeat = player.repeatTrack ? "track" : player.repeatContext ? "context" : "off";
        next.devices.clear();
        next.hasElsewhere = false;
        next.elsewhere = Biscotti::Connect::Elsewhere();
        for (auto& device : m_device->devices()) {
            Biscotti::Connect::Device shown { device.id, device.name, deviceKind(device.type), device.id == m_device->activeDeviceId() };
            shown.volume = device.volume >= 0 ? static_cast<int>((device.volume * 100 + 32767) / 65535) : -1;
            next.devices.push_back(shown);
            if (shown.active && !player.active) {
                next.hasElsewhere = true;
                next.elsewhere.deviceId = device.id;
                next.elsewhere.deviceName = device.name;
                next.elsewhere.deviceKind = shown.kind;
                next.elsewhere.paused = m_device->remotePaused();
                if (!m_device->remoteTrackUri().empty()) {
                    ContextTrack remote;
                    remote.uri = m_device->remoteTrackUri();
                    next.elsewhere.hasTrack = true;
                    next.elsewhere.track = toTrack(remote);
                }
            }
        }
        int64_t sleepAt = m_device->sleepAt();
        next.sleep.mode = sleepAt == 0 ? "off" : sleepAt < 0 ? "track" : "timer";
        next.sleep.minutes = sleepAt > 0 ? m_device->sleepMinutes() : 0;
        int64_t now = static_cast<int64_t>(m_parts.clock.unixMs());
        next.sleep.endsInMs = sleepAt > 0 ? std::max<int64_t>(sleepAt - now, 0) : 0;
        next.liked.clear();
        for (auto& track : next.queue) {
            if (m_device->liked(track.id))
                next.liked.push_back(track.id);
        }
        for (auto& uri : m_device->likedUris()) {
            if (std::find(next.liked.begin(), next.liked.end(), uri) == next.liked.end())
                next.liked.push_back(uri);
        }
    }
    // A new serial is a jump the page lands on at once: a seek or a playback load.
    uint64_t positionSerial = m_device->positionSerial();
    auto positionEvent = [&](const Biscotti::Connect::Snapshot& s) {
        auto event = eventFor("position", s);
        if (!event.json.empty() && event.json.back() == '}')
            event.json.insert(event.json.size() - 1, ",\"serial\":" + std::to_string(positionSerial));
        return event;
    };
    std::lock_guard<std::mutex> locker(m_lock);
    if (!changed) {
        // Nothing but the position, state and error can differ from the last snapshot on a plain tick.
        if (next.state != m_snapshot.state) {
            m_events.push_back(eventFor("state", next));
            ++m_eventsBuilt;
        }
        if (next.error != m_snapshot.error) {
            m_events.push_back(eventFor("error", next));
            ++m_eventsBuilt;
        }
        if (next.positionMs != m_snapshot.positionMs || positionSerial != m_shownPositionSerial) {
            m_events.push_back(positionEvent(next));
            ++m_eventsBuilt;
        }
        m_shownPositionSerial = positionSerial;
        m_snapshot = next;
        m_playback = playback;
        return;
    }
    for (const char* type : { "state", "error", "track", "queue", "mode", "devices", "liked", "elsewhere", "sleep", "position" }) {
        // The sleep timer's time left moves on its own, so only a new end time or mode is an event.
        if (std::string(type) == "sleep" && changed) {
            int64_t sleepAt = m_device->sleepAt();
            if (sleepAt == m_shownSleepAt && next.sleep.minutes == m_snapshot.sleep.minutes)
                continue;
            m_shownSleepAt = sleepAt;
            m_events.push_back(eventFor(type, next));
            ++m_eventsBuilt;
            continue;
        }
        auto event = eventFor(type, next);
        m_eventsBuilt += 2;
        bool newSerial = std::string(type) == "position" && positionSerial != m_shownPositionSerial;
        if (event.json != eventFor(type, m_snapshot).json || newSerial)
            m_events.push_back(std::string(type) == "position" ? positionEvent(next) : event);
    }
    m_shownPositionSerial = positionSerial;
    m_snapshot = next;
    m_playback = playback;
}

void SessionDriver::setReconnecting(bool on, const char* what)
{
    if (on == m_reconnecting)
        return;
    m_reconnecting = on;
    m_deviceChanged = true;
    log(on ? std::string("driver: reconnecting to ") + what + ", the page shows the chip"
           : std::string("driver: reconnected, the chip goes"));
    if (!m_device) {
        std::lock_guard<std::mutex> locker(m_lock);
        m_snapshot.state = on ? "reconnecting" : stateName(m_machine.state());
        m_events.push_back(eventFor("state", m_snapshot));
    }
}

void SessionDriver::checkQuietLimit()
{
    if (!m_quietSince || m_parts.clock.monotonicMs() - m_quietSince < kQuietReconnectMs)
        return;
    log("driver: no access point for " + std::to_string(kQuietReconnectMs / 1000) + " s, showing the reconnect screen");
    m_quietSince = 0;
    setReconnecting(false, "");
    m_machine.handle(Event::Disconnected);
    setText("Signing in", "");
    if (m_session && m_session->status() == ApSession::Status::Waiting)
        onStatus(ApSession::Status::Waiting);
}

void SessionDriver::applyPending()
{
    std::vector<CommandRequest> pending;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        pending.swap(m_pending);
    }
    for (auto& request : pending) {
        bool done = false;
        int sent = m_device->ownCommandsSent();
        if (request.command == Command::Next || request.command == Command::Previous || request.command == Command::PlayContext || request.command == Command::PlayQueued)
            m_localTrackAt = m_parts.clock.monotonicMs();
        switch (request.command) {
        case Command::Play: done = m_device->play(); break;
        case Command::Pause: done = m_device->pause(); break;
        case Command::Seek: done = m_device->seek(static_cast<int64_t>(request.number)); break;
        case Command::Next: done = m_device->next(); break;
        case Command::Previous: done = m_device->previous(); break;
        case Command::Shuffle: done = m_device->setShuffle(request.flag); break;
        case Command::Repeat: done = m_device->setRepeat(request.text); break;
        case Command::Like: done = m_device->like(request.text, request.flag); break;
        case Command::PlayContext: done = m_device->playFromPage(request.text, request.track); break;
        case Command::AddToQueue: done = m_device->queueFromPage(request.text); break;
        case Command::RemoveFromQueue: done = m_device->removeFromQueue(request.text); break;
        case Command::MoveInQueue: done = m_device->moveInQueue(request.text, static_cast<int>(request.number)); break;
        case Command::ClearQueue: done = m_device->clearQueue(); break;
        case Command::PlayNext: done = m_device->playNextFromPage(request.text); break;
        case Command::PlayQueued: done = m_device->playQueued(request.text); break;
        case Command::Transfer: done = m_device->transferTo(request.text); break;
        case Command::SleepTimer: done = m_device->setSleepTimer(static_cast<int>(request.number)); break;
        case Command::ForgetAccount:
        case Command::PairWithCode:
        case Command::SetSetting:
        case Command::RetryNow:
        case Command::Video: break;
        }
        if (done && m_device->ownCommandsSent() != sent) {
            m_ownCommand = request.command;
            m_ownUri = request.command == Command::Like ? request.text : std::string();
        }
        if (!done)
            commandFailed(request.command, failureReason(request.command, *m_device), "had nothing to act on",
                request.command == Command::Like ? request.text : std::string());
        else if (request.command == Command::Like) {
            // Each like the page sent answers once, likeDone or commandFailed, in the order sent.
            std::string json = "{\"uri\":";
            Biscotti::Connect::appendString(json, request.text);
            json += request.flag ? ",\"liked\":true}" : ",\"liked\":false}";
            std::lock_guard<std::mutex> locker(m_lock);
            m_events.push_back({ "likeDone", json });
        }
    }
}

// What the page's banner says about a command that was taken and then failed. Only the command's
// name and the reason class go out, never the server's text. A like also names the uri the page
// sent, so the page reverts that heart and no other.
void SessionDriver::commandFailed(Biscotti::Connect::Command command, const char* reason, const char* how, const std::string& uri)
{
    const char* name = Biscotti::Connect::commandName(command);
    log(std::string("driver: the page's ") + name + " " + how + ", " + reason);
    std::lock_guard<std::mutex> locker(m_lock);
    std::string json = std::string("{\"command\":\"") + name + "\",\"reason\":\"" + reason + "\"";
    if (!uri.empty()) {
        json += ",\"uri\":";
        Biscotti::Connect::appendString(json, uri);
    }
    m_events.push_back({ "commandFailed", json + "}" });
}

void SessionDriver::restartPairing()
{
    if (!m_pairing)
        return;
    m_pairing->stop();
    if (!m_pairing->start())
        log("driver: the pairing server didn't come back");
}

// False when the stored credential is still there, which the pairing screen says.
bool SessionDriver::forget(const char* why)
{
    log(std::string("driver: forgetting the account, ") + why);
    if (m_device) {
        m_device->stop();
        m_device->forgetDevices();
    }
    m_parts.storage.remove(kKnownDevicesFile);
    resetCatalog();
    m_credential.wipe();
    m_storedLogin.wipe();
    m_signedInAgain = false;
    m_quietSince = 0;
    setReconnecting(false, "");
    if (m_session)
        m_session->close();
    bool removed = m_store.forget();
    if (!removed)
        log("driver: credentials.bin is still there after the wipe");
    if (m_deviceCode && m_deviceCode->status() != DeviceCode::Status::Idle)
        stopPairCode("the account was forgotten");
    // A poll still out on the sign-in thread keeps the old code and login, so its token never signs in.
    m_deviceCode.reset();
    m_pairCodeLogin = std::make_shared<LoginMaterial>();
    m_pairJobOut = false;
    m_machine.handle(Event::Forgotten);
    if (m_machine.state() == State::Pairing)
        m_machine.handle(Event::PairingStopped);
    m_pairingNote = removed ? "" : "Couldn't remove the saved account. Choose " + m_options.pairing.deviceName + " in Spotify on your phone.";
    setText(m_pairingNote, "");
    restartPairing();
    return removed;
}

// The phone's "log out" of this device: the same as Forget, with a line on the pairing screen.
void SessionDriver::signedOutRemotely()
{
    if (forget("the phone signed it out"))
        setText("Signed out from your phone. Choose " + m_options.pairing.deviceName + " in Spotify on your phone.", "");
}

// The page's pairWithCode, the code's own step, and the token it gives going to the access point
// the way a phone's login does. A welcome ends it, whichever way the sign-in came.
void SessionDriver::stepPairCode()
{
    if (m_off->pairBusy)
        return;
    if (m_pairJobOut && m_deviceCode) {
        m_pairJobOut = false;
        DeviceCode::Status done = m_deviceCode->status();
        if (done != m_pairJobBefore && done != DeviceCode::Status::Done)
            log(std::string("pairing code: ") + deviceCodeStatusName(done));
    }
    int request = m_pairCodeRequest.exchange(0);
    if (request == 2 && m_deviceCode && m_deviceCode->status() != DeviceCode::Status::Idle)
        stopPairCode("the page stopped it");
    else if (request == 1 && signedInState(m_machine.state()))
        log("pairing code: not started, already signed in");
    else if (request == 1) {
        if (!m_deviceCode) {
            DeviceCode::Callbacks callbacks;
            callbacks.login = [held = m_pairCodeLogin](LoginMaterial& login) {
                held->wipe();
                held->userName = std::move(login.userName);
                held->authType = login.authType;
                held->authData = std::move(login.authData);
                login.wipe();
            };
            callbacks.log = m_log;
            m_deviceCode = std::make_shared<DeviceCode>(*m_off->pairHttp, m_parts.clock, kKeymasterClientId, callbacks);
        }
        m_pairCodeLogin->wipe();
        m_pairCodeSent = false;
        m_deviceCode->start();
        log("pairing code: requesting");
    }
    if (!m_deviceCode)
        return;
    DeviceCode::Status before = m_deviceCode->status();
    if (m_parts.executor && m_deviceCode->requestDue()) {
        m_off->pairBusy = true;
        auto hold = std::make_shared<Hold<Off>>(m_off, &Off::pairBusy);
        m_pairJobBefore = before;
        m_pairJobOut = true;
        if (m_parts.executor->post(Row::ApSignIn, [code = m_deviceCode, hold] { code->step(); }))
            return;
        m_off->pairBusy = false;
        m_pairJobOut = false;
        log("pairing code: the sign-in thread took no request, so this one runs here");
    }
    m_deviceCode->step();
    DeviceCode::Status after = m_deviceCode->status();
    if (after != before && after != DeviceCode::Status::Done)
        log(std::string("pairing code: ") + deviceCodeStatusName(after));
    if (!m_pairCodeLogin->authData.empty()) {
        log("driver: the pairing code was approved, signing in with its token");
        LoginMaterial login;
        login.userName = std::move(m_pairCodeLogin->userName);
        login.authType = m_pairCodeLogin->authType;
        login.authData = std::move(m_pairCodeLogin->authData);
        m_pairCodeLogin->wipe();
        State state = m_machine.state();
        if (state == State::Unpaired || state == State::Pairing)
            m_machine.handle(Event::CredentialReceived);
        m_pairCodeSent = true;
        onLogin(login);
        login.wipe();
    }
    if (m_deviceCode->status() != DeviceCode::Status::Idle) {
        ApSession::Status session = m_session ? m_session->status() : ApSession::Status::Idle;
        if (session == ApSession::Status::Ready || signedInState(m_machine.state())) {
            if (m_pairCodeSent)
                log("driver: signed in with the pairing code");
            stopPairCode(m_pairCodeSent ? nullptr : "signed in another way");
            return;
        }
        if (m_pairCodeSent && session == ApSession::Status::Failed) {
            log("pairing code: the access point refused the token");
            stopPairCode(nullptr);
            return;
        }
    }
    publishPairCode();
}

void SessionDriver::stopPairCode(const char* why)
{
    if (m_deviceCode)
        m_deviceCode->stop();
    m_pairCodeLogin->wipe();
    m_pairCodeSent = false;
    if (why)
        log(std::string("pairing code: stopped, ") + why);
    publishPairCode();
}

void SessionDriver::publishPairCode()
{
    Biscotti::Connect::PairingCode next;
    if (m_deviceCode) {
        switch (m_deviceCode->status()) {
        case DeviceCode::Status::Waiting:
            next.code = m_deviceCode->userCode();
            next.url = m_deviceCode->url();
            next.link = m_deviceCode->link();
            next.expiresInMs = m_deviceCode->expiresInMs();
            next.status = "waiting";
            break;
        case DeviceCode::Status::Expired: next.status = "expired"; break;
        case DeviceCode::Status::Error: next.status = "error"; break;
        case DeviceCode::Status::Idle:
        case DeviceCode::Status::Requesting:
        case DeviceCode::Status::Done: break;
        }
    }
    uint64_t now = m_parts.clock.monotonicMs();
    std::lock_guard<std::mutex> locker(m_lock);
    auto& shown = m_snapshot.pairingCode;
    bool same = shown.code == next.code && shown.url == next.url && shown.link == next.link && shown.status == next.status;
    if (same && (next.status != "waiting" || now - m_pairCodeShownAt < kPairCodeRefreshMs))
        return;
    m_snapshot.pairingCode = next;
    m_pairCodeShownAt = now;
    m_events.push_back(eventFor("pairingCode", m_snapshot));
}

void SessionDriver::stepNetwork(uint32_t waitMs)
{
    if (m_forgetRequested.exchange(false))
        forget("the page asked for it");
    if (m_retryNowRequested.exchange(false) && m_session)
        m_session->retryNow();
    applySettings();
    updateAccount();
    if (m_signedOut.exchange(false))
        signedOutRemotely();
    // The wait is shared between mDNS and the pairing server, the access point's socket while it's
    // signed in, and the dealer while the device is on, so none of them goes unread in a reconnect.
    bool ready = m_session && m_session->status() == ApSession::Status::Ready;
    bool deviceOn = m_device && m_device->status() != ConnectDevice::Status::Idle && m_device->status() != ConnectDevice::Status::Refused;
    uint32_t shares = 1 + (ready ? 1 : 0) + (deviceOn ? 1 : 0);
    uint32_t share = waitMs / shares;
    uint32_t pairingWait = waitMs - share * (shares - 1);
    if (m_pairing) {
        m_pairing->setEager(!signedInState(m_machine.state()) || m_quietSince != 0);
        m_pairing->step(pairingWait);
        watchLink();
    }
    signInStored();
    stepPairCode();
    if (m_session)
        m_session->step(ready ? share : 0);
    checkQuietLimit();
    answerCatalog();
    if (!m_device)
        return;
    applyPending();
    m_device->step(deviceOn ? share : 0);
    if (m_deviceRefused) {
        m_deviceRefused = false;
        onDeviceRefused();
    }
    syncDevice();
    updateLyrics();
    updateVideo();
}

void SessionDriver::stopNetwork()
{
    waitOffThread();
    if (m_device)
        m_device->stop();
    m_catalog.reset();
    m_catalogSide.reset();
    m_lyrics.reset();
    m_video.reset();
    m_videoUri.clear();
    m_device.reset();
    m_credential.wipe();
    m_storedLogin.wipe();
    m_deviceCode.reset();
    m_pairCodeLogin = std::make_shared<LoginMaterial>();
    m_pairCodeSent = false;
    if (m_session)
        m_session->close();
    if (m_pairing)
        m_pairing->stop();
    m_session.reset();
    m_pairing.reset();
}

bool SessionDriver::command(const CommandRequest& request)
{
    if (request.command == Command::SetSetting) {
        {
            std::lock_guard<std::mutex> locker(m_lock);
            for (auto& name : m_snapshot.settings.locked) {
                if (name == request.text) {
                    log("driver: setSetting " + request.text + " refused, env.txt sets it");
                    return false;
                }
            }
        }
        int value = static_cast<int>(request.number);
        if (request.text == "quality")
            m_wantQuality = value;
        else if (request.text == "normalize")
            m_wantNormalize = value;
        else if (request.text == "lyrics")
            m_wantLyrics = value;
        else
            m_wantGamePad = value;
        return true;
    }
    if (request.command == Command::Video) {
        if (!m_options.video)
            return false;
        m_videoWant = request.flag ? 1 : 0;
        return true;
    }
    if (request.command == Command::ForgetAccount) {
        m_forgetRequested = true;
        return true;
    }
    if (request.command == Command::RetryNow) {
        m_retryNowRequested = true;
        return true;
    }
    if (request.command == Command::PairWithCode) {
        if (!m_options.pairCode)
            return false;
        if (request.flag) {
            std::lock_guard<std::mutex> locker(m_lock);
            if (m_snapshot.state != "unpaired" && m_snapshot.state != "pairing" && m_snapshot.state != "error")
                return false;
        }
        m_pairCodeRequest = request.flag ? 1 : 2;
        return true;
    }
    if (!connectOn())
        return false;
    std::lock_guard<std::mutex> locker(m_lock);
    // Through the quiet reconnect the player still has the track, so Play and Pause act on it here
    // and connect-state hears once the device is back.
    bool local = (request.command == Command::Play || request.command == Command::Pause) && m_snapshot.state == "reconnecting"
        && takesCommands(m_playback);
    bool connected = takesCommands(m_snapshot.state) || local;
    // A like and a play from the page name their own track, and a transfer is most useful when this
    // device has none: the music is on another device and the page asks for it back.
    bool needsTrack = request.command != Command::Like && request.command != Command::PlayContext && request.command != Command::Transfer;
    if (!connected || (needsTrack && !m_snapshot.hasTrack) || m_pending.size() >= kMaxPendingCommands) {
        log(std::string("driver: the page's ") + Biscotti::Connect::commandName(request.command) + " was turned away, "
            + (!connected ? "not signed in to connect-state" : needsTrack && !m_snapshot.hasTrack ? "no track here" : "too many waiting"));
        return false;
    }
    m_pending.push_back(request);
    return true;
}

uint32_t SessionDriver::catalog(const Biscotti::Connect::CatalogRequest& request)
{
    if (!connectOn()) {
        log("catalog: " + request.kind + " refused, Connect is off");
        return 0;
    }
    std::string state;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        bool connected = takesCatalog(m_snapshot.state);
        if (connected && m_catalogPending.size() < kMaxPendingCatalog) {
            if (++m_lastCatalogId == 0)
                ++m_lastCatalogId;
            m_catalogPending.emplace_back(m_lastCatalogId, request);
            return m_lastCatalogId;
        }
        state = connected ? std::string() : m_snapshot.state;
    }
    log("catalog: " + request.kind + " refused, " + (state.empty() ? std::to_string(kMaxPendingCatalog) + " already waiting" : "the state is " + state));
    return 0;
}

CatalogItem SessionDriver::nowPlaying() const
{
    CatalogItem item;
    if (!m_device || !m_device->state().active)
        return item;
    item.uri = m_device->state().track.uri;
    if (auto* info = m_device->trackInfo(item.uri)) {
        item.title = info->name;
        item.covers.art = info->artUrl;
        item.covers.thumb = info->thumbUrl.empty() ? info->artUrl : info->thumbUrl;
    }
    return item;
}

void SessionDriver::catalogError(uint32_t id, const std::string& kind, const char* why)
{
    std::string json = catalogErrorJson(id, kind);
    log("catalog: " + kind + " answered with an error, " + why);
    std::lock_guard<std::mutex> locker(m_lock);
    m_events.push_back({ "catalog", json });
}

// One request a step. On the catalog row the next waits for the one out, so the rest stay queued,
// and the row's answer joins the events from there.
void SessionDriver::answerCatalog()
{
    if (m_off->catalogBusy)
        return;
    std::pair<uint32_t, Biscotti::Connect::CatalogRequest> next;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        if (m_catalogPending.empty())
            return;
        next = m_catalogPending.front();
        m_catalogPending.erase(m_catalogPending.begin());
    }
    if (!m_device || m_device->status() != ConnectDevice::Status::Ready || !(m_catalog || m_catalogSide)) {
        catalogError(next.first, next.second.kind, "the device isn't on the list");
        return;
    }
    if (!m_catalogSide) {
        std::string json = m_catalog->run(next.first, next.second);
        std::lock_guard<std::mutex> locker(m_lock);
        m_events.push_back({ "catalog", json });
        return;
    }
    CatalogSide::Context context;
    context.country = m_session ? m_session->country() : std::string();
    context.playing = nowPlaying();
    context.userName = m_credential.userName;
    context.credential = m_credential.authData;
    m_off->catalogBusy = true;
    auto hold = std::make_shared<Hold<Off>>(m_off, &Off::catalogBusy);
    uint32_t account;
    {
        std::lock_guard<std::mutex> locker(m_off->lock);
        account = m_off->account;
    }
    bool posted = m_parts.executor->post(Row::Catalog, [side = m_catalogSide, off = m_off, hold, account, id = next.first, request = next.second, context = std::move(context)]() mutable {
        std::string json = side->run(id, request, std::move(context));
        std::lock_guard<std::mutex> locker(off->lock);
        off->answers.push_back({ "catalog", account == off->account ? json : catalogErrorJson(id, request.kind) });
    });
    if (!posted) {
        m_off->catalogBusy = false;
        catalogError(next.first, next.second.kind, "the catalog thread took no request");
    }
}

// The page hears lyricsState loading as soon as a track is the playing one, and the answer once it
// has played kLyricsSettleMs. The answer waits one step, so a skip the dealer told about while the
// request was out drops it.
void SessionDriver::updateLyrics()
{
    if (!m_lyrics)
        return;
    std::string uri, cover;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        if (m_snapshot.hasTrack) {
            uri = m_snapshot.track.id;
            cover = m_snapshot.track.artUrl;
        }
    }
    uint64_t now = m_parts.clock.monotonicMs();
    if (m_lyricsHeld) {
        m_lyricsHeld = false;
        if (m_lyricsHeldUri != uri)
            log("lyrics: dropped an answer, the track changed while it was asked for");
        else {
            auto& result = m_lyricsHeldResult;
            const char* state = "error";
            switch (result.outcome) {
            case LyricsSource::Outcome::Found: state = "ready"; break;
            case LyricsSource::Outcome::None: state = "none"; break;
            case LyricsSource::Outcome::Refused: state = "refused"; break;
            case LyricsSource::Outcome::Error:
                if (m_lyricsRetries < kLyricsRetries) {
                    m_lyricsRetryAt = now + kLyricsRetryMs;
                    log("lyrics: asking again in " + std::to_string(kLyricsRetryMs / 1000) + " s, retry " + std::to_string(m_lyricsRetries + 1) + " of "
                        + std::to_string(kLyricsRetries));
                } else
                    state = "failed";
                break;
            }
            if (result.outcome == LyricsSource::Outcome::Found) {
                std::lock_guard<std::mutex> locker(m_lock);
                m_events.push_back({ "lyrics", lyricsEventJSON(uri, result.lyrics) });
            }
            pushLyricsState(uri, state);
        }
        m_lyricsHeldResult = LyricsSource::Result();
    }
    if (uri != m_lyricsUri) {
        m_lyricsUri = uri;
        m_lyricsSince = now;
        m_lyricsAsked = false;
        m_lyricsRetries = 0;
        m_lyricsRetryAt = 0;
        if (uri.empty())
            return;
        if (lyricsTrackId(uri).empty()) {
            m_lyricsAsked = true;
            pushLyricsState(uri, "none");
        } else
            pushLyricsState(uri, "loading");
        return;
    }
    if (m_lyricsAgain.exchange(false) && !uri.empty() && m_lyricsAsked && !m_lyricsRetryAt && !lyricsTrackId(uri).empty()) {
        log("lyrics: the page loaded again, sending the playing track's again");
        m_lyricsAsked = false;
    }
    if (!uri.empty() && m_lyricsAsked && m_lyricsRetryAt && now >= m_lyricsRetryAt) {
        m_lyricsRetryAt = 0;
        ++m_lyricsRetries;
        m_lyricsAsked = false;
    }
    if (uri.empty() || m_lyricsAsked || now - m_lyricsSince < kLyricsSettleMs)
        return;
    m_lyricsAsked = true;
    m_lyricsHeldResult = m_lyrics->fetch(uri, cover);
    m_lyricsHeldUri = uri;
    m_lyricsHeld = true;
    if (m_lyricsHeldResult.cached)
        updateLyrics();
}

// The page's settings, taken on the network thread, which owns the player and the lyrics. A
// changed quality or loudness is the next track's, since the one loading or playing has its file
// and its gain already; lyrics start or stop for the playing track at once.
void SessionDriver::applySettings()
{
    int quality = m_wantQuality.exchange(0);
    int normalize = m_wantNormalize.exchange(-1);
    int lyrics = m_wantLyrics.exchange(-1);
    int gamePad = m_wantGamePad.exchange(-1);
    if (!quality && normalize < 0 && lyrics < 0 && gamePad < 0)
        return;
    if (quality && m_parts.player)
        m_parts.player->setQuality(quality);
    if (normalize >= 0 && m_parts.player)
        m_parts.player->setNormalize(normalize == 1);
    if (lyrics >= 0 && (lyrics == 1) != m_options.lyrics) {
        m_options.lyrics = lyrics == 1;
        if (!m_options.lyrics) {
            m_lyrics.reset();
            m_lyricsHeld = false;
            if (!m_lyricsUri.empty())
                pushLyricsState(m_lyricsUri, "none");
            m_lyricsUri.clear();
        } else if (m_device && !m_lyrics)
            m_lyrics = std::make_unique<LyricsSource>(m_device->spclient(), m_parts.clock, m_log);
    }
    Biscotti::Connect::Settings shown;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        auto& settings = m_snapshot.settings;
        if (quality)
            settings.quality = quality;
        if (normalize >= 0)
            settings.normalize = normalize == 1;
        if (lyrics >= 0)
            settings.lyrics = lyrics == 1;
        if (gamePad >= 0)
            settings.gamePad = gamePad == 1;
        shown = settings;
        if (!m_options.keepSettings)
            m_events.push_back(eventFor("settings", m_snapshot));
    }
    // Written outside the lock, which the engine thread's snapshot and event reads take, so a slow
    // card holds only this thread. kept says whether settings.txt has these values.
    if (m_options.keepSettings) {
        bool written = m_parts.storage.write("settings.txt", savedSettingsText(shown.quality, shown.normalize, shown.lyrics, shown.gamePad));
        if (!written)
            log("settings: settings.txt wasn't written, the change lasts until the app closes");
        {
            std::lock_guard<std::mutex> locker(m_lock);
            m_snapshot.settings.kept = written;
            m_events.push_back(eventFor("settings", m_snapshot));
        }
        if (!written)
            commandFailed(Command::SetSetting, "not-saved", "wasn't saved");
    }
    log("settings: quality " + std::to_string(shown.quality) + ", loudness " + (shown.normalize ? "on" : "off") + ", lyrics " + (shown.lyrics ? "on" : "off")
        + ", display " + (shown.gamePad ? "GamePad Optimized" : "Mirrored") + (gamePad >= 0 ? ", display mode is for the next start" : "")
        + (quality ? ", quality is for the next track" : ""));
}

// Whether the page says the login wasn't stored. The snapshot carries it, so a page that loads
// after the sign-in still shows it.
void SessionDriver::setLoginSaveFailed(bool failed)
{
    std::lock_guard<std::mutex> locker(m_lock);
    if (m_snapshot.loginSaveFailed == failed)
        return;
    m_snapshot.loginSaveFailed = failed;
    m_events.push_back(eventFor("account", m_snapshot));
}

// The account the page shows follows the credential: the sign-in sets it, forgetting clears it,
// and loginSaveFailed with it.
void SessionDriver::updateAccount()
{
    std::lock_guard<std::mutex> locker(m_lock);
    if (m_snapshot.account == m_credential.userName)
        return;
    m_snapshot.account = m_credential.userName;
    if (m_snapshot.account.empty())
        m_snapshot.loginSaveFailed = false;
    m_events.push_back(eventFor("account", m_snapshot));
}

// The page hears videoState once the track has played kVideoSettleMs, so a run of skips asks for
// nothing. Only "ready" makes the page show its pill; none and marked are for the log. A show from
// the page is answered with the stream only when the playing track's answer was ready. The state says
// whether the track started without a command from the page (a transfer, the phone, the queue running
// on), which is when the page opens the video by itself.
void SessionDriver::updateVideo()
{
    if (!m_video)
        return;
    std::string uri;
    {
        std::lock_guard<std::mutex> locker(m_lock);
        if (m_snapshot.hasTrack)
            uri = m_snapshot.track.id;
    }
    uint64_t now = m_parts.clock.monotonicMs();
    if (uri != m_videoUri) {
        if (!m_shapeLogged)
            logTrackShape("not asked, the track changed first");
        m_shapeLogged = false;
        if (!uri.empty())
            ++m_shapeTracks;
        m_videoUri = uri;
        m_videoSince = now;
        m_videoAuto = !m_localTrackAt || now - m_localTrackAt > kLocalTrackMs;
        m_videoAsked = false;
        m_videoRetries = 0;
        m_videoRetryAt = 0;
        m_videoResult = VideoSource::Result();
        m_videoWant = -1;
    }
    int want = m_videoWant.exchange(-1);
    if (want == 1 && m_videoAsked && m_videoResult.state == VideoSource::State::Ready) {
        log("video: showing the video for " + uri);
        std::lock_guard<std::mutex> locker(m_lock);
        m_events.push_back({ "videoStream", videoStreamJSON(uri, m_videoResult.stream) });
    } else if (want == 1)
        log("video: the page asked to show a video the playing track has no stream for");
    if (uri.empty())
        return;
    if (m_videoAsked && m_videoRetryAt && now >= m_videoRetryAt) {
        m_videoRetryAt = 0;
        ++m_videoRetries;
        m_videoAsked = false;
    }
    if (m_videoAsked || now - m_videoSince < kVideoSettleMs)
        return;
    m_videoAsked = true;
    int probesBefore = m_video->shapeRequests();
    m_videoResult = m_video->probe(uri);
    if (m_options.videoShape) {
        const auto& result = m_videoResult;
        const char* field38 = result.state == VideoSource::State::Error ? "unknown, the ask failed" : result.videos ? "present" : "absent";
        if (!m_shapeLogged)
            logTrackShape(field38);
        log("shape: track " + std::to_string(m_shapeTracks) + ": video path extended-metadata ask " + videoStateName(result.state) + ", "
            + std::to_string(result.videos) + " original_video message(s), " + (result.cached ? "from the cache" : "asked now") + ", "
            + std::to_string(m_video->shapeRequests() - probesBefore) + " gid probe(s)");
    }
    if (m_videoResult.state == VideoSource::State::Error && m_videoRetries < kVideoRetries)
        m_videoRetryAt = now + kVideoRetryMs;
    std::lock_guard<std::mutex> locker(m_lock);
    m_events.push_back({ "videoState", videoStateJSON(uri, videoStateName(m_videoResult.state), m_options.videoFullscreen, m_videoAuto) });
}

// CONNECT_VIDEO_SHAPE: one line for the playing track with the video flags its message carried and
// whether the extended metadata has original_video (field 38 of the track).
void SessionDriver::logTrackShape(const char* field38)
{
    m_shapeLogged = true;
    if (!m_options.videoShape || m_videoUri.empty() || !m_device)
        return;
    log(trackFlagsLine(m_shapeTracks, m_device->trackFlags(m_videoUri), field38));
}

void SessionDriver::pushLyricsState(const std::string& uri, const char* state)
{
    std::lock_guard<std::mutex> locker(m_lock);
    m_events.push_back({ "lyricsState", lyricsStateJSON(uri, state) });
}

Snapshot SessionDriver::snapshot()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_snapshot;
}

std::string SessionDriver::playbackState()
{
    std::lock_guard<std::mutex> locker(m_lock);
    return m_playback;
}

std::vector<Biscotti::Connect::Event> SessionDriver::takeEvents()
{
    std::lock_guard<std::mutex> locker(m_lock);
    {
        std::lock_guard<std::mutex> answers(m_off->lock);
        for (auto& answer : m_off->answers)
            m_events.push_back(std::move(answer));
        m_off->answers.clear();
    }
    return std::exchange(m_events, { });
}

} // namespace App
