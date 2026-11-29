#include "ConnectDevice.h"

#include "Base64.h"
#include "Clock.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace App {

namespace {

inline constexpr const char* kClusterUri = "hm://connect-state/v1/cluster";
inline constexpr const char* kVolumeUri = "hm://connect-state/v1/connect/volume";
inline constexpr const char* kLogoutUri = "hm://connect-state/v1/connect/logout";

inline constexpr const char* kCollectionUri = "hm://collection/";

// Pushes the device has no use for past that: the account's library, playlists, the social feed
// and the connection-state notices that aren't the cluster.
inline constexpr const char* kIgnoredUris[] = {
    kCollectionUri,
    "hm://playlist/",
    "hm://social-connect/",
    "hm://socialgraph/",
    "hm://connect-state/v1/connect/",
    "hm://pusher/",
    "hm://notifications/",
    "hm://remote-config/",
};

// A dealer uri cut to its first two path parts, so no user name or id in a later part gets logged.
std::string uriKind(const std::string& uri)
{
    size_t start = uri.find("://");
    start = start == std::string::npos ? 0 : start + 3;
    size_t end = uri.find('/', start);
    if (end != std::string::npos)
        end = uri.find('/', end + 1);
    std::string kind = uri.substr(0, end == std::string::npos ? uri.size() : end);
    size_t query = kind.find_first_of("?#");
    if (query != std::string::npos)
        kind.resize(query);
    return kind.size() > 64 ? kind.substr(0, 64) : kind;
}
// How long a failed page, metadata or liked lookup waits before it is asked again.
inline constexpr uint32_t kLookupRetryMs = 5000;
// How far a transfer moves the position on from the old player's timestamp.
inline constexpr int64_t kMaxCatchUpMs = 60000;
// The least time between two log lines about the position a state PUT carries.
inline constexpr uint64_t kPositionLogMs = 10000;
// Refusals of the NewDevice PUT before the page is told.
inline constexpr int kPutRefusalsBeforeNotice = 3;
inline constexpr const char* kCommandIdent = "hm://connect-state/v1/player/command";

bool startsWith(const std::string& text, const char* prefix)
{
    return text.compare(0, strlen(prefix), prefix) == 0;
}

// What goes in the log for something the service named: its length and nothing else past 32
// characters of a fixed vocabulary.
std::string shortName(const std::string& text)
{
    return text.size() > 32 ? text.substr(0, 32) : text;
}

// What a page command and its relay over the dealer both carry: the endpoint and the fields it
// acts on, so two of the same endpoint with different tracks, lists or timers don't match each
// other. A sleep timer's duration_s counts in whole minutes, rounded to the nearest, since the
// dealer moves it by a second or so either way. add_to_queue keys on the uri alone, since the
// page's copy has no uid and the relay could carry one.
std::string commandKey(const JsonValue& command)
{
    const std::string& endpoint = command["endpoint"].string();
    std::string key = endpoint + '|';
    if (endpoint == "play")
        key += command["context"]["uri"].string() + '|' + command["options"]["skip_to"]["track_uri"].string();
    else if (endpoint == "add_to_queue")
        key += command["track"]["uri"].string();
    else if (endpoint == "skip_next")
        key += command["track"]["uid"].string() + '|' + command["track"]["uri"].string();
    else if (endpoint == "set_queue") {
        for (auto& track : command["next_tracks"].items())
            key += track["uri"].string() + ' ' + track["uid"].string() + ',';
    } else if (endpoint == "set_sleep_timer") {
        key += command["timer_type"]["type"].string();
        int64_t seconds = command["timer_type"]["duration_s"].integer(0);
        if (seconds > 0)
            key += '|' + std::to_string((seconds + 30) / 60);
    }
    return key;
}

uint32_t retryAfterMs(const std::string& header)
{
    if (header.empty() || header.size() > 6)
        return kDefaultRetryAfterMs;
    uint32_t seconds = 0;
    for (char c : header) {
        if (c < '0' || c > '9')
            return kDefaultRetryAfterMs;
        seconds = seconds * 10 + (c - '0');
    }
    return std::min<uint32_t>(seconds, 600) * 1000;
}

} // namespace

const char* connectStatusName(ConnectDevice::Status status)
{
    switch (status) {
    case ConnectDevice::Status::Idle: return "idle";
    case ConnectDevice::Status::SigningIn: return "signing in";
    case ConnectDevice::Status::Connecting: return "connecting";
    case ConnectDevice::Status::Ready: return "ready";
    case ConnectDevice::Status::Refused: return "refused";
    }
    return "";
}

ConnectDevice::ConnectDevice(Parts parts, Options options, Callbacks callbacks)
    : m_parts(parts)
    , m_options(std::move(options))
    , m_callbacks(std::move(callbacks))
    , m_probe(m_options.videoShape, m_options.videoTypes, [this](const std::string& line) { log(line); })
    , m_tokens(parts.http, parts.clock, m_options.clientId, m_options.deviceId)
    , m_resolver(parts.http)
    , m_spclient(parts.http, m_resolver, [this](std::string& out, bool force) { return token(out, force); })
    , m_dealer(parts.tls, parts.clock, parts.random, Dealer::Callbacks {
        [this](std::string& host, uint16_t& port) {
            auto address = m_resolver.dealer();
            host = address.host;
            port = address.port;
            return true;
        },
        [this](std::string& out, bool force) { return token(out, force); },
        [this](const std::string& id) { onConnection(id); },
        [this](const DealerEnvelope& envelope) { onMessage(envelope); },
        [this](const DealerEnvelope& envelope, const JsonValue& command) { return onRequest(envelope, command); },
        [this](const std::string&) {
            m_resolver.dealerFailed();
            m_registerPending = false;
        },
        [this](const std::string& line) { log(line); } })
{
    m_tokens.setLog([this](const std::string& line) { log(line); });
    m_resolver.setLog([this](const std::string& line) { log(line); });
    m_spclient.setLog([this](const std::string& line) { log(line); });
}

ConnectDevice::~ConnectDevice()
{
    m_dealer.stop();
    m_tokens.clear();
}

void ConnectDevice::log(const std::string& line)
{
    if (m_callbacks.log)
        m_callbacks.log(line);
}

void ConnectDevice::changed()
{
    if (m_callbacks.changed)
        m_callbacks.changed();
}

void ConnectDevice::setStatus(Status status)
{
    if (m_status == status)
        return;
    log(std::string("connect: ") + connectStatusName(m_status) + " to " + connectStatusName(status));
    m_status = status;
    changed();
}

std::string ConnectDevice::newId()
{
    uint8_t bytes[16];
    if (!m_parts.random.fill(bytes, sizeof(bytes))) {
        uint64_t now = m_parts.clock.unixMs();
        for (size_t i = 0; i < sizeof(bytes); ++i)
            bytes[i] = static_cast<uint8_t>(now >> (8 * (i % 8))) ^ static_cast<uint8_t>(i * 31);
    }
    return hexString(bytes, sizeof(bytes));
}

TokenProvider::Result ConnectDevice::token(std::string& out, bool force)
{
    auto result = m_tokens.token(out, force);
    if (result == TokenProvider::Result::Refused)
        m_tokenRefused = true;
    return result;
}

void ConnectDevice::start(const std::string& userName, const std::vector<uint8_t>& credential)
{
    m_dealer.stop();
    // Device names are the account's, so they stay across a reconnect and go with another sign-in.
    if (userName != m_namesUser) {
        forgetDevices();
        m_namesUser = userName;
    }
    m_tokens.setCredential(userName, credential);
    m_tokenRefused = false;
    m_tokenRetryAt = m_parts.clock.monotonicMs();
    m_tokenBackoffMs = kFirstTokenBackoffMs;
    m_registerPending = false;
    if (m_state.sessionId.empty())
        m_state.sessionId = newId();
    log("connect: starting, credential " + std::to_string(credential.size()) + " bytes");
    setStatus(Status::SigningIn);
}

void ConnectDevice::stop()
{
    if (m_state.active && !m_dealer.connectionId().empty()) {
        m_state.active = false;
        m_state.playing = false;
        if (m_status == Status::Ready)
            putState(PutReason::BecameInactive);
        else
            log("connect: the dealer isn't ready, so the goodbye isn't sent");
    }
    m_dealer.stop();
    m_tokens.clear();
    m_transferWaiting = false;
    m_parts.player.stop();
    m_state = PlayerState();
    m_context.clear();
    m_order.clear();
    m_queue.clear();
    m_playingFromQueue = false;
    m_outsideContext = false;
    m_nextPageUrl.clear();
    m_pageRetryAt = 0;
    m_liked.clear();
    m_likedRetryAt.clear();
    m_metadataTries.clear();
    m_metadataRetryAt.clear();
    m_metadataSettled = false;
    m_likedSettled = false;
    m_likedCheckedUri.clear();
    m_recent.clear();
    m_notice.clear();
    m_skipsInRow = 0;
    m_failedPlayback.clear();
    m_reloadOnPlay = false;
    m_putRefusals = 0;
    m_registerPending = false;
    m_putDirty = false;
    m_devices.clear();
    m_namesSummary.clear();
    m_activeDeviceId.clear();
    m_sleepMinutes = 0;
    m_ownEndpoint.clear();
    m_ownKey.clear();
    m_ownJson.clear();
    m_ownDeadline = 0;
    m_late.clear();
    m_remoteTrackUri.clear();
    m_remotePaused = false;
    m_resumePoints.clear();
    m_resumeRead = false;
    m_resumeWrittenFor.clear();
    setStatus(Status::Idle);
}

void ConnectDevice::step(uint32_t waitMs)
{
    uint64_t now = m_parts.clock.monotonicMs();
    switch (m_status) {
    case Status::Idle:
    case Status::Refused:
        return;
    case Status::SigningIn: {
        if (now < m_tokenRetryAt) {
            m_parts.clock.sleepMs(static_cast<uint32_t>(std::min<uint64_t>(waitMs, m_tokenRetryAt - now)));
            return;
        }
        std::string out;
        auto result = token(out, false);
        out.assign(out.size(), '\0');
        if (result == TokenProvider::Result::Ok) {
            m_tokenBackoffMs = kFirstTokenBackoffMs;
            setStatus(Status::Connecting);
            m_dealer.start();
        } else if (result == TokenProvider::Result::Unavailable) {
            log("connect: no token yet, again in " + std::to_string(m_tokenBackoffMs) + " ms");
            m_tokenRetryAt = now + m_tokenBackoffMs;
            m_tokenBackoffMs = std::min(m_tokenBackoffMs * 2, kMaxTokenBackoffMs);
        }
        break;
    }
    case Status::Connecting:
    case Status::Ready:
        if (!m_tokens.fresh(kTokenRefreshAheadMs) && now >= m_tokenRetryAt) {
            std::string out;
            auto result = token(out, true);
            out.assign(out.size(), '\0');
            if (result == TokenProvider::Result::Unavailable)
                m_tokenRetryAt = now + 30000;
        }
        if (!m_tokenRefused)
            m_dealer.step(waitMs);
        if (m_registerPending && !m_tokenRefused && m_parts.clock.monotonicMs() >= m_putBlockedUntil) {
            if (putState(PutReason::NewDevice)) {
                m_registerPending = false;
                log("connect: on the device list");
                setStatus(Status::Ready);
            } else if (m_putBlockedUntil <= m_parts.clock.monotonicMs())
                m_putBlockedUntil = m_parts.clock.monotonicMs() + 2000;
        }
        m_parts.player.step();
        if (m_status == Status::Ready && !m_tokenRefused) {
            watchPlayer();
            if (m_state.active && m_state.playing && !m_state.paused && m_parts.player.ended()) {
                log("connect: the track ended");
                advance(true);
            }
            checkSleep();
            readResumePoints();
            writeResumePoint(false);
            moreContextIfLow();
            ensureMetadata();
            ensureLiked();
            checkOwnCommand();
            checkTransferArrived();
            flushPut();
        }
        break;
    }
    if (m_tokenRefused && m_status != Status::Refused) {
        log("connect: login5 refused the credential");
        m_dealer.stop();
        m_registerPending = false;
        setStatus(Status::Refused);
        if (m_callbacks.refused)
            m_callbacks.refused();
    }
}

void ConnectDevice::onConnection(const std::string&)
{
    // A new connection id: the device goes on the list again with it.
    m_registerPending = true;
    m_putBlockedUntil = 0;
    if (m_status == Status::Ready)
        setStatus(Status::Connecting);
}

void ConnectDevice::onMessage(const DealerEnvelope& envelope)
{
    if (startsWith(envelope.uri, kClusterUri)) {
        probeCluster(envelope.payload);
        ClusterUpdate update;
        if (!parseClusterUpdate(envelope.payload.data(), envelope.payload.size(), update)) {
            log("connect: a cluster update that doesn't parse, " + std::to_string(envelope.payload.size()) + " bytes");
            return;
        }
        onCluster(update);
        return;
    }
    if (startsWith(envelope.uri, kVolumeUri)) {
        log("connect: a volume command, ignored: the TV or the GamePad sets the volume");
        return;
    }
    if (startsWith(envelope.uri, kLogoutUri)) {
        log("connect: a logout message, signing out");
        if (m_callbacks.loggedOut)
            m_callbacks.loggedOut();
        return;
    }
    // A change to the account's library, maybe a like from the phone: the playing song's heart is
    // asked again.
    if (startsWith(envelope.uri, kCollectionUri)) {
        m_likedCheckedUri.clear();
        m_likedSettled = false;
    }
    std::string kind = uriKind(envelope.uri);
    bool ignored = false;
    for (const char* prefix : kIgnoredUris)
        ignored = ignored || startsWith(envelope.uri, prefix);
    // The first of each kind, then every 20th, so a busy library doesn't fill the log.
    unsigned& seen = m_messageKinds[kind];
    if (seen++ % 20 == 0)
        log(std::string("connect: ") + (ignored ? "a message that isn't for a player, ignored: " : "a message nothing listens to: ") + kind
            + ", " + std::to_string(envelope.payload.size()) + " bytes, " + std::to_string(seen) + " so far");
}

namespace {

// A name that is empty, holds the device's own id, or is one long run of letters and digits with
// no space and several digits (a UUID, a hash), which is what the cluster carries for a device it
// has no description of right now.
bool nameIsAnId(const std::string& name, const std::string& id)
{
    if (name.empty() || name == id)
        return true;
    if (id.size() >= 8 && name.find(id) != std::string::npos)
        return true;
    if (name.size() < 16)
        return false;
    int digits = 0;
    for (char c : name) {
        if (std::isdigit(static_cast<unsigned char>(c)))
            ++digits;
        else if (!std::isalpha(static_cast<unsigned char>(c)) && c != '-' && c != '_' && c != '.' && c != ':' && c != '|')
            return false;
    }
    return digits >= 4;
}

} // namespace

void ConnectDevice::forgetDevices()
{
    m_knownDevices.clear();
    m_namesUser.clear();
    m_knownChanged = false;
}

namespace {

// The cache text's first line, for the account it was written for: a hash of the account's name,
// so the file doesn't carry the name itself.
std::string accountLine(const std::string& userName)
{
    uint64_t hash = 14695981039346656037ull;
    for (char c : userName) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull;
    }
    char text[32];
    snprintf(text, sizeof(text), "account=%016llx", static_cast<unsigned long long>(hash));
    return text;
}

bool cacheTextFits(const std::string& text, size_t limit)
{
    if (text.empty() || text.size() > limit)
        return false;
    for (char c : text)
        if (c == '\n' || c == '\r' || c == '\0')
            return false;
    return true;
}

} // namespace

std::string ConnectDevice::knownDevicesText() const
{
    std::vector<std::pair<uint64_t, std::string>> lines;
    for (auto& [id, known] : m_knownDevices) {
        if (!cacheTextFits(id, kMaxKnownIdBytes) || id.find('=') != std::string::npos)
            continue;
        std::string name = cacheTextFits(known.name, kMaxKnownNameBytes) ? known.name : std::string();
        lines.push_back({ known.seen, id + "=" + std::to_string(known.type) + "," + name });
    }
    // Oldest first, so the next start drops the same ones first.
    std::sort(lines.begin(), lines.end());
    std::string text = accountLine(m_namesUser) + "\n";
    for (auto& line : lines)
        text += line.second + "\n";
    return text;
}

void ConnectDevice::loadKnownDevices(const std::string& userName, const std::string& text)
{
    size_t end = text.find('\n');
    if (userName.empty() || end == std::string::npos || text.compare(0, end, accountLine(userName)) != 0)
        return;
    m_knownDevices.clear();
    m_namesUser = userName;
    int taken = 0;
    for (size_t at = end + 1; at < text.size();) {
        end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        size_t equals = line.find('=');
        size_t comma = line.find(',', equals == std::string::npos ? 0 : equals);
        if (equals == std::string::npos || comma == std::string::npos || equals == 0 || equals > kMaxKnownIdBytes
            || comma == equals + 1 || comma - equals > 11 || line.size() - comma - 1 > kMaxKnownNameBytes)
            continue;
        std::string type = line.substr(equals + 1, comma - equals - 1);
        if (type.find_first_not_of("0123456789") != std::string::npos)
            continue;
        KnownDevice known;
        known.type = static_cast<uint32_t>(strtoul(type.c_str(), nullptr, 10));
        known.name = line.substr(comma + 1);
        if (known.name.empty() && known.type == 0)
            continue;
        known.seen = ++m_knownSerial;
        rememberDevice(line.substr(0, equals), known);
        ++taken;
    }
    m_knownChanged = false;
    log("connect: " + std::to_string(taken) + " device names read back");
}

bool ConnectDevice::takeKnownDevicesChanged()
{
    bool changed = m_knownChanged;
    m_knownChanged = false;
    return changed;
}

void ConnectDevice::rememberDevice(const std::string& id, const KnownDevice& known)
{
    auto it = m_knownDevices.find(id);
    if (it == m_knownDevices.end() || it->second.name != known.name || it->second.type != known.type)
        m_knownChanged = true;
    m_knownDevices[id] = known;
    while (m_knownDevices.size() > kMaxKnownDevices) {
        auto oldest = m_knownDevices.begin();
        for (auto it = m_knownDevices.begin(); it != m_knownDevices.end(); ++it)
            if (it->second.seen < oldest->second.seen)
                oldest = it;
        m_knownDevices.erase(oldest);
    }
}

void ConnectDevice::takeDevices(const Cluster& cluster)
{
    std::vector<ClusterDevice> devices;
    // Counts only, never ids or names, for the log.
    int noName = 0, kept = 0, keptByAlias = 0, keptByDedup = 0, described = 0, unknown = 0, noType = 0, typesKept = 0, aliases = 0;
    uint32_t namelessFields = 0;
    for (auto& device : cluster.devices) {
        if (device.id == m_options.deviceId || (!device.alias.empty() && device.alias == m_options.deviceId))
            continue;
        devices.push_back(device);
        ClusterDevice& shown = devices.back();
        if (!shown.alias.empty())
            ++aliases;
        KnownDevice known;
        bool found = false;
        bool byAlias = false;
        bool byDedup = false;
        std::string dedupKey = shown.dedupId.empty() ? std::string() : kDedupKeyPrefix + shown.dedupId;
        auto it = m_knownDevices.find(shown.id);
        if (it != m_knownDevices.end()) {
            known = it->second;
            found = true;
        } else if (!shown.alias.empty() && (it = m_knownDevices.find(shown.alias)) != m_knownDevices.end()) {
            known = it->second;
            found = byAlias = true;
        } else if (!dedupKey.empty() && (it = m_knownDevices.find(dedupKey)) != m_knownDevices.end()) {
            known = it->second;
            found = byDedup = true;
        }
        bool realName = shown.hasName && shown.name != "Unknown device" && !nameIsAnId(shown.name, shown.id)
            && (shown.alias.empty() || !nameIsAnId(shown.name, shown.alias));
        if (realName)
            known.name = shown.name;
        else {
            ++noName;
            namelessFields |= shown.infoFields;
            if (found && !known.name.empty()) {
                shown.name = known.name;
                ++kept;
                keptByAlias += byAlias ? 1 : 0;
                keptByDedup += byDedup ? 1 : 0;
            } else if (!shown.aliasName.empty() && !nameIsAnId(shown.aliasName, shown.id)) {
                shown.name = shown.aliasName;
                ++described;
            } else if (!shown.model.empty() && !nameIsAnId(shown.model, shown.id)) {
                shown.name = shown.model;
                ++described;
            } else {
                shown.name = "Unknown device";
                ++unknown;
            }
        }
        if (shown.hasType && shown.type != 0)
            known.type = shown.type;
        else {
            ++noType;
            if (known.type != 0) {
                shown.type = known.type;
                ++typesKept;
            }
        }
        if (!realName && known.name.empty() && known.type == 0)
            continue;
        known.seen = ++m_knownSerial;
        rememberDevice(shown.id, known);
        if (!shown.alias.empty())
            rememberDevice(shown.alias, known);
        if (!dedupKey.empty())
            rememberDevice(dedupKey, known);
    }
    std::string fields;
    for (int number = 1; number < 32; ++number)
        if (namelessFields & (1u << number))
            fields += (fields.empty() ? "" : " ") + std::to_string(number);
    std::string summary = std::to_string(noName) + " of " + std::to_string(devices.size()) + " other devices came without a name, "
        + std::to_string(kept) + " keep the last one seen (" + std::to_string(keptByAlias) + " by their second id, " + std::to_string(keptByDedup)
        + " by their deduplication id), " + std::to_string(described) + " show a model or alias and " + std::to_string(unknown)
        + " show as Unknown device" + (fields.empty() ? std::string() : ", their device_info fields " + fields) + "; " + std::to_string(noType) + " came without a type, " + std::to_string(typesKept) + " keep the last one; "
        + std::to_string(aliases) + " carry a second id; " + std::to_string(m_knownDevices.size()) + " ids known";
    if (summary != m_namesSummary && (noName || noType || !m_namesSummary.empty()))
        log("connect: " + summary);
    m_namesSummary = summary;
    bool same = devices.size() == m_devices.size() && cluster.activeDeviceId == m_activeDeviceId;
    for (size_t i = 0; same && i < devices.size(); ++i)
        same = devices[i].id == m_devices[i].id && devices[i].name == m_devices[i].name && devices[i].type == m_devices[i].type
            && devices[i].volume == m_devices[i].volume;
    m_devices = std::move(devices);
    m_activeDeviceId = cluster.activeDeviceId;
    // What another active device plays, for the page's "playing on".
    bool elsewhere = !cluster.activeDeviceId.empty() && cluster.activeDeviceId != m_options.deviceId;
    std::string remote = elsewhere && isPlayableUri(cluster.playerTrackUri) ? cluster.playerTrackUri : std::string();
    bool remotePaused = elsewhere && cluster.playerPaused;
    if (remote != m_remoteTrackUri || remotePaused != m_remotePaused) {
        same = false;
        if (remote != m_remoteTrackUri)
            log(remote.empty() ? "connect: no track playing on another device" : "connect: another device plays a "
                + std::string(isSpotifyUri(remote, "episode") ? "episode" : "track"));
        m_remoteTrackUri = remote;
        m_remotePaused = remotePaused;
    }
    if (!same) {
        log("connect: " + std::to_string(m_devices.size()) + " other devices on the account");
        changed();
    }
}

void ConnectDevice::onCluster(const ClusterUpdate& update)
{
    if (!update.hasCluster)
        return;
    const Cluster& cluster = update.cluster;
    takeDevices(cluster);
    if (cluster.activeDeviceId == m_options.deviceId || !m_state.active || cluster.activeDeviceId.empty())
        return;
    uint64_t stamp = cluster.playerTimestamp ? cluster.playerTimestamp : cluster.changedAt;
    bool clockTrusted = static_cast<int64_t>(m_parts.clock.unixMs() / 1000) >= App::kTrustedClockFloor;
    if (!clockTrusted)
        log("connect: the clock is before 2020, so the update isn't compared with this device's turn");
    if (!clockTrusted || stamp > m_activatedAt) {
        log("connect: another device took over");
        becomeInactive(true);
    } else
        log("connect: a cluster update older than this device's turn, ignored");
}

bool ConnectDevice::onRequest(const DealerEnvelope& envelope, const JsonValue& request)
{
    if (envelope.uri != kCommandIdent) {
        log("connect: a request nothing handles");
        return false;
    }
    if (m_status != Status::Ready) {
        log("connect: a command before the device is on the list");
        return false;
    }
    uint32_t messageId = static_cast<uint32_t>(request["message_id"].integer(0));
    const std::string& sender = request["sent_by_device_id"].string();
    const JsonValue& command = request["command"];
    std::string endpoint = command["endpoint"].string();
    if (messageId) {
        for (auto& seen : m_recent) {
            if (seen.sender == sender && seen.messageId == messageId) {
                log("connect: " + shortName(endpoint) + " again with the same message id, not applied twice");
                return seen.applied;
            }
        }
    }
    // A retry with the same id gets the answer the first one got.
    auto remember = [&](bool applied) {
        if (!messageId)
            return applied;
        m_recent.push_back({ sender, messageId, applied });
        if (m_recent.size() > kRecentCommands)
            m_recent.erase(m_recent.begin());
        return applied;
    };
    m_lastCommandDevice = sender;
    m_lastCommandId = messageId;
    // Which device connect-state names as the sender of a relayed command isn't known, so the
    // endpoint and the fields it acts on match it. Relays come in the order they were sent, so one
    // that matches a command already applied here goes with that one before the one still waiting.
    std::string key = commandKey(command);
    uint64_t now = m_parts.clock.monotonicMs();
    auto late = std::find_if(m_late.begin(), m_late.end(), [&](const std::pair<std::string, uint64_t>& entry) { return entry.first == key && now < entry.second; });
    if (late != m_late.end()) {
        m_late.erase(late);
        log("connect: the page's " + shortName(endpoint) + " came back over the dealer after it was applied here, not applied twice");
        return remember(true);
    }
    if (!m_ownEndpoint.empty() && key == m_ownKey) {
        log("connect: the page's " + shortName(endpoint) + " came back over the dealer");
        m_ownEndpoint.clear();
        m_ownKey.clear();
        m_ownJson.clear();
    } else if (!m_ownEndpoint.empty() && endpoint == m_ownEndpoint) {
        log("connect: a " + shortName(endpoint) + " over the dealer doesn't match the page's waiting one, page " + m_ownKey.substr(0, 240)
            + ", dealer " + key.substr(0, 240));
    }
    bool applied = command.isObject() && applyCommand(endpoint, command);
    log("connect: " + shortName(endpoint) + (applied ? " applied" : " refused"));
    if (applied) {
        ++m_commandsApplied;
        markDirty(endpoint == "transfer" || endpoint == "play");
        changed();
    }
    return remember(applied);
}

bool ConnectDevice::applyCommand(const std::string& endpoint, const JsonValue& command)
{
    if (endpoint == "transfer")
        return transfer(command);
    if (endpoint == "play")
        return playCommand(command);
    if (endpoint == "pause")
        return pause();
    if (endpoint == "resume")
        return play();
    if (endpoint == "seek_to") {
        int64_t position = command["value"].integer(-1);
        if (position < 0)
            position = command["position"].integer(-1);
        return position >= 0 && seek(position);
    }
    if (endpoint == "skip_next")
        return skipNext(command);
    if (endpoint == "skip_prev")
        return previous();
    if (endpoint == "set_shuffling_context")
        return setShuffle(command["value"].boolean());
    if (endpoint == "set_repeating_context") {
        if (!m_state.active)
            return false;
        m_state.repeatContext = command["value"].boolean();
        if (!m_state.repeatContext)
            m_state.repeatTrack = false;
        return true;
    }
    if (endpoint == "set_repeating_track") {
        if (!m_state.active)
            return false;
        m_state.repeatTrack = command["value"].boolean();
        return true;
    }
    if (endpoint == "set_options")
        return setOptions(command);
    if (endpoint == "add_to_queue")
        return addToQueue(command);
    if (endpoint == "set_queue")
        return setQueue(command);
    if (endpoint == "set_sleep_timer")
        return setSleepTimerCommand(command);
    if (endpoint == "update_context")
        return updateContext(command);
    return false;
}

void ConnectDevice::becomeActive()
{
    if (m_state.active)
        return;
    m_state.active = true;
    m_activatedAt = m_parts.clock.unixMs();
    m_state.startedPlayingAt = m_activatedAt;
    m_state.sessionId = newId();
    log("connect: this device is active now");
}

void ConnectDevice::becomeInactive(bool notify)
{
    writeResumePoint(true);
    m_sleepMinutes = 0;
    m_state.sleep = PlayerState::Sleep::None;
    m_parts.player.pause();
    m_state.positionMs = m_parts.player.position();
    m_state.active = false;
    m_state.playing = false;
    m_state.paused = false;
    m_putDirty = false;
    if (notify)
        putState(PutReason::BecameInactive);
    changed();
}

// The video probes' look at a cluster update: the key names on the active device's current track,
// and with CONNECT_VIDEO_TYPES=1 the shape of its player state the first time after a transfer.
void ConnectDevice::probeCluster(const std::vector<uint8_t>& payload)
{
    if (!m_probe.keysOn() && !m_probe.stateOn())
        return;
    ProtoField state, track;
    if (!protoFindPath(payload.data(), payload.size(), { 1, 3 }, state))
        return;
    m_probe.playerState(state.data, state.size);
    if (protoFindBytes(state.data, state.size, 7, track))
        m_probe.trackKeys("cluster player state track", track.data, track.size);
}

bool ConnectDevice::transfer(const JsonValue& command)
{
    std::vector<uint8_t> data;
    TransferState transferred;
    if (!base64Decode(command["data"].string(), data) || !parseTransferState(data.data(), data.size(), transferred)) {
        log("connect: a transfer whose state doesn't parse, " + std::to_string(data.size()) + " bytes");
        return false;
    }
    if (m_probe.keysOn() || m_probe.stateOn()) {
        ProtoField playback, current;
        if (protoFindBytes(data.data(), data.size(), 2, playback)) {
            m_probe.transferred(playback.data, playback.size);
            if (protoFindBytes(playback.data, playback.size, 5, current))
                m_probe.trackKeys("transfer current track", current.data, current.size);
        }
    }
    std::string restorePaused = command["options"]["restore_paused"].string();
    becomeActive();
    m_state.shuffle = transferred.shuffle;
    m_state.repeatContext = transferred.repeatContext;
    m_state.repeatTrack = transferred.repeatTrack;
    m_state.origin = transferred.origin;
    ContextPages pages;
    pages.uri = transferred.contextUri == "-" ? std::string() : transferred.contextUri;
    pages.url = transferred.contextUrl;
    pages.tracks = transferred.contextTracks;
    pages.pageUrls = transferred.pageUrls;
    pages.nextPageUrl = transferred.nextPageUrl;
    if (pages.tracks.empty())
        resolveContextPages(pages);
    if (pages.tracks.empty() && !transferred.current.uri.empty()) {
        ContextTrack only = transferred.current;
        only.provider = "context";
        pages.tracks.push_back(only);
    }
    m_queue = transferred.queue;
    m_state.contextUri = pages.uri;
    m_state.contextUrl = pages.url;
    std::string uid = transferred.currentUid.empty() ? transferred.current.uid : transferred.currentUid;
    loadContext(pages, uid, transferred.current.uri, -1);
    if (m_state.track.uri.empty()) {
        log("connect: transferred with nothing to play");
        m_parts.player.stop();
        return true;
    }
    bool paused = transferred.paused;
    if (restorePaused == "resume")
        paused = false;
    else if (restorePaused == "pause")
        paused = true;
    log(std::string("connect: transfer from a player that was ") + (transferred.paused ? "paused" : "playing") + ", restore_paused "
        + (restorePaused.empty() ? "not set" : restorePaused.size() > 16 ? "?" : restorePaused) + ", so it starts "
        + (paused ? "paused" : "playing"));
    int64_t position = transferred.positionMs;
    uint64_t now = m_parts.clock.unixMs();
    if (!transferred.paused && transferred.timestamp > 0 && now > static_cast<uint64_t>(transferred.timestamp)) {
        if (static_cast<int64_t>(now / 1000) < App::kTrustedClockFloor)
            log("connect: the clock is before 2020, so the transfer's position isn't moved on");
        else {
            int64_t behind = static_cast<int64_t>(now - transferred.timestamp);
            if (behind > kMaxCatchUpMs)
                log("connect: the transfer's state is " + std::to_string(behind / 1000) + " s old, the position moves on " + std::to_string(kMaxCatchUpMs / 1000) + " s");
            position += std::min<int64_t>(behind, kMaxCatchUpMs);
        }
    }
    loadCurrent(position, !paused);
    return true;
}

bool ConnectDevice::resolveContextPages(ContextPages& pages)
{
    std::string target = !pages.pageUrls.empty() ? pages.pageUrls.front() : pages.uri;
    if (target.empty() || !(startsWith(target, "spotify:") || startsWith(target, "hm://")))
        return false;
    auto result = m_spclient.contextResolve(target);
    if (!result.ok())
        return false;
    JsonValue root;
    if (!parseJson(result.body, root)) {
        log("connect: context-resolve answered something that isn't JSON, " + std::to_string(result.body.size()) + " bytes");
        return false;
    }
    ContextPages resolved;
    readContextJson(root, resolved);
    if (resolved.tracks.empty() && root["tracks"].isArray()) {
        // A single page.
        JsonValue wrapper;
        for (auto& track : root["tracks"].items()) {
            ContextTrack item;
            if (resolved.tracks.size() < kMaxContextTracks && readTrackJson(track, item)) {
                item.provider = "context";
                resolved.tracks.push_back(item);
            }
        }
        resolved.nextPageUrl = root["next_page_url"].string();
    }
    pages.tracks.insert(pages.tracks.end(), resolved.tracks.begin(), resolved.tracks.end());
    if (pages.tracks.size() > kMaxContextTracks)
        pages.tracks.resize(kMaxContextTracks);
    pages.nextPageUrl = resolved.nextPageUrl;
    if (pages.url.empty())
        pages.url = resolved.url;
    log("connect: context resolved, " + std::to_string(resolved.tracks.size()) + " tracks");
    return true;
}

void ConnectDevice::loadContext(const ContextPages& pages, const std::string& wantUid, const std::string& wantUri, int64_t wantIndex)
{
    m_context = pages.tracks;
    m_nextPageUrl = pages.nextPageUrl;
    m_playingFromQueue = false;
    m_outsideContext = false;
    size_t at = m_context.size();
    if (!wantUid.empty()) {
        for (size_t i = 0; i < m_context.size() && at == m_context.size(); ++i) {
            if (m_context[i].uid == wantUid)
                at = i;
        }
    }
    if (at == m_context.size() && !wantUri.empty()) {
        for (size_t i = 0; i < m_context.size() && at == m_context.size(); ++i) {
            if (m_context[i].uri == wantUri)
                at = i;
        }
    }
    if (at == m_context.size() && wantIndex >= 0 && static_cast<size_t>(wantIndex) < m_context.size())
        at = static_cast<size_t>(wantIndex);
    if (at == m_context.size() && !wantUri.empty() && !m_context.empty() && wantIndex < 0) {
        // The current track isn't in the context: it plays first, from the queue, and the
        // context follows from its start.
        m_order.resize(m_context.size());
        for (size_t i = 0; i < m_order.size(); ++i)
            m_order[i] = i;
        m_orderAt = 0;
        ContextTrack current;
        current.uri = wantUri;
        current.uid = wantUid;
        current.provider = "queue";
        m_state.track = current;
        m_state.index = 0;
        m_playingFromQueue = true;
        m_outsideContext = true;
        if (m_state.shuffle)
            buildOrder(true);
        updateQueueState();
        return;
    }
    if (at == m_context.size())
        at = 0;
    m_order.resize(m_context.size());
    for (size_t i = 0; i < m_order.size(); ++i)
        m_order[i] = i;
    m_orderAt = at;
    if (m_context.empty()) {
        m_state.track = ContextTrack();
        m_state.index = 0;
    } else {
        m_state.track = m_context[at];
        m_state.index = static_cast<uint32_t>(at);
        if (m_state.shuffle)
            buildOrder(true);
    }
    updateQueueState();
}

void ConnectDevice::buildOrder(bool keepCurrent)
{
    size_t current = m_order.empty() ? 0 : m_order[std::min(m_orderAt, m_order.size() - 1)];
    m_order.resize(m_context.size());
    for (size_t i = 0; i < m_order.size(); ++i)
        m_order[i] = i;
    if (m_order.empty()) {
        m_orderAt = 0;
        return;
    }
    if (!m_state.shuffle) {
        m_orderAt = keepCurrent ? std::min(current, m_order.size() - 1) : 0;
        return;
    }
    // The current track first, the rest in a random order.
    std::swap(m_order[0], m_order[std::min(current, m_order.size() - 1)]);
    uint8_t seed[8] = { };
    m_parts.random.fill(seed, sizeof(seed));
    uint64_t state = 0x9e3779b97f4a7c15ull;
    for (uint8_t byte : seed)
        state = (state ^ byte) * 0x100000001b3ull;
    for (size_t i = m_order.size() - 1; i > 1; --i) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        size_t j = 1 + static_cast<size_t>(state % i);
        std::swap(m_order[i], m_order[j]);
    }
    m_orderAt = 0;
}

void ConnectDevice::updateQueueState()
{
    m_state.prevTracks.clear();
    m_state.nextTracks.clear();
    size_t from = m_orderAt > kMaxPrevTracks ? m_orderAt - kMaxPrevTracks : 0;
    size_t until = m_playingFromQueue ? m_orderAt + 1 : m_orderAt;
    if (m_playingFromQueue && m_outsideContext && m_order.size())
        until = 0;
    for (size_t i = from; i < until && i < m_order.size(); ++i)
        m_state.prevTracks.push_back(m_context[m_order[i]]);
    for (auto& track : m_queue) {
        if (m_state.nextTracks.size() >= kMaxNextTracks)
            break;
        m_state.nextTracks.push_back(track);
    }
    size_t next = m_playingFromQueue ? until : m_orderAt + 1;
    for (size_t i = next; i < m_order.size() && m_state.nextTracks.size() < kMaxNextTracks; ++i)
        m_state.nextTracks.push_back(m_context[m_order[i]]);
    // A revision that changes when the list does.
    uint64_t hash = 1469598103934665603ull;
    for (auto& track : m_state.nextTracks) {
        for (char c : track.uri + track.uid)
            hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    }
    m_state.queueRevision = std::to_string(hash);
}

void ConnectDevice::loadCurrent(int64_t positionMs, bool play)
{
    ++m_positionSerial;
    if (m_state.track.uri.empty()) {
        m_parts.player.stop();
        m_state.playing = false;
        m_state.paused = false;
        return;
    }
    const TrackInfo* info = trackInfo(m_state.track.uri);
    m_state.durationMs = info ? info->durationMs : 0;
    if (positionMs == 0 && isSpotifyUri(m_state.track.uri, "episode")) {
        readResumePoints();
        auto found = m_resumePoints.find(m_state.track.uri);
        if (found != m_resumePoints.end() && found->second > 0 && (!m_state.durationMs || found->second < m_state.durationMs - 5000)) {
            positionMs = found->second;
            log("connect: the episode resumes at " + std::to_string(positionMs / 1000) + " s from the account's resume point");
        } else
            log(std::string("connect: the episode starts from the top, ") + (found == m_resumePoints.end() ? "no resume point" : "it was finished"));
    }
    if (m_state.durationMs && positionMs > m_state.durationMs)
        positionMs = m_state.durationMs;
    m_state.playbackId = newId();
    m_parts.player.load(m_state.track.uri, m_state.durationMs, positionMs, play);
    m_state.playing = true;
    m_state.paused = !play;
    m_state.buffering = false;
    m_state.positionMs = positionMs;
    m_state.positionAt = m_parts.clock.unixMs();
    changed();
    ensureMetadata();
}

bool ConnectDevice::advance(bool natural)
{
    if (!m_state.active || m_state.track.uri.empty())
        return false;
    writeResumePoint(true);
    bool sleepNow = natural && m_state.sleep == PlayerState::Sleep::EndOfTrack;
    if (natural && m_state.repeatTrack && !sleepNow) {
        loadCurrent(0, true);
        markDirty();
        return true;
    }
    bool play = !sleepNow;
    if (sleepNow) {
        log("connect: the sleep timer ran out at the end of the track, pausing");
        m_sleepMinutes = 0;
        m_state.sleep = PlayerState::Sleep::None;
    }
    if (!m_queue.empty()) {
        m_state.track = m_queue.front();
        m_queue.erase(m_queue.begin());
        // The context goes on after the queue from the track that was playing.
        if (!m_playingFromQueue && !m_order.empty())
            m_playingFromQueue = true;
        else if (m_playingFromQueue && m_order.empty())
            m_playingFromQueue = true;
    } else if (m_order.empty()) {
        play = false;
    } else {
        size_t next = m_playingFromQueue && m_outsideContext ? 0 : m_orderAt + 1;
        if (m_playingFromQueue)
            log("connect: the queued track is done, the context goes on at " + std::to_string(next) + (m_outsideContext ? " (the first track)" : ""));
        if (next >= m_order.size()) {
            next = 0;
            if (!m_state.repeatContext)
                play = false;
        }
        if (sleepNow)
            play = false;
        m_orderAt = next;
        m_playingFromQueue = false;
        m_outsideContext = false;
        m_state.track = m_context[m_order[m_orderAt]];
        m_state.index = static_cast<uint32_t>(m_order[m_orderAt]);
    }
    updateQueueState();
    loadCurrent(0, play);
    markDirty();
    changed();
    return true;
}

void ConnectDevice::watchPlayer()
{
    int home = m_parts.player.foregroundChange();
    if (home < 0 && m_state.playing && !m_state.paused) {
        log("connect: the HOME menu took the audio, pausing");
        pause();
        m_homePaused = true;
    } else if (home > 0 && m_homePaused) {
        m_homePaused = false;
        if (m_state.playing && m_state.paused) {
            log("connect: the audio is back, playing again");
            play();
        }
    }
    if (!m_state.active || !m_state.playing)
        return;
    PlayerFailure failure = m_parts.player.failure();
    if (failure.kind != PlayerFailure::Kind::None) {
        if (m_failedPlayback == m_state.playbackId)
            return;
        m_failedPlayback = m_state.playbackId;
        bool down = failure.kind == PlayerFailure::Kind::PlayerDown;
        bool silent = failure.kind == PlayerFailure::Kind::NoAudioOutput;
        if (down || silent || failure.kind == PlayerFailure::Kind::Network || failure.kind == PlayerFailure::Kind::KeyTimeout) {
            char held[160];
            snprintf(held, sizeof(held), "connect: track %u in the context can't load (%s, code 0x%04x), pausing on it until play",
                m_state.index, playerFailureName(failure.kind), failure.code);
            log(held);
            m_notice = down ? "The audio player didn't start" : silent ? "The sound output didn't open" : "Can't reach Spotify";
            m_reloadOnPlay = true;
            pause();
            changed();
            return;
        }
        ++m_skipsInRow;
        char line[160];
        snprintf(line, sizeof(line), "connect: track %u in the context can't play (%s, code 0x%04x), %d in a row",
            m_state.index, playerFailureName(failure.kind), failure.code, m_skipsInRow);
        log(line);
        if (m_skipsInRow >= kMaxSkipsInRow) {
            // It stays on this one, paused, until play is pressed.
            log("connect: " + std::to_string(m_skipsInRow) + " tracks in a row can't play, pausing");
            m_notice = "None of these tracks can be played here";
            pause();
            return;
        }
        m_notice = "This track can't be played here";
        bool paused = m_state.paused;
        advance(false);
        if (paused)
            pause();
        changed();
        return;
    }
    int64_t at = m_parts.player.position();
    if (at > 0 && !m_notice.empty() && !m_state.paused) {
        m_notice.clear();
        m_skipsInRow = 0;
        changed();
    }
    bool buffering = m_parts.player.buffering();
    if (buffering != m_state.buffering) {
        m_state.buffering = buffering;
        markDirty();
        changed();
    }
    // The track after this one, so it can follow with no gap.
    // No preload with the sleep timer at the end of the track, so the next one doesn't follow gaplessly.
    if (m_state.durationMs > 0 && at >= m_state.durationMs - kPreloadAheadMs && m_preloadedFor != preloadKey()
        && m_state.sleep != PlayerState::Sleep::EndOfTrack) {
        m_preloadedFor = preloadKey();
        const ContextTrack* next = m_state.repeatTrack ? &m_state.track : m_state.nextTracks.empty() ? nullptr : &m_state.nextTracks.front();
        log("connect: preloading " + (next ? shortName(next->uri) : std::string("nothing")));
        if (next && !next->uri.empty()) {
            const TrackInfo* info = trackInfo(next->uri);
            m_parts.player.preload(next->uri, info ? info->durationMs : 0);
        }
    }
}

std::string ConnectDevice::preloadKey() const
{
    const ContextTrack* next = m_state.repeatTrack ? &m_state.track : m_state.nextTracks.empty() ? nullptr : &m_state.nextTracks.front();
    return m_state.playbackId + (next ? next->uri : std::string());
}

void ConnectDevice::moreContextIfLow()
{
    if (!m_state.active || m_nextPageUrl.empty() || m_context.size() >= kMaxContextTracks)
        return;
    if (m_order.size() > m_orderAt + 3)
        return;
    uint64_t now = m_parts.clock.monotonicMs();
    if (now < m_pageRetryAt)
        return;
    std::string url = m_nextPageUrl;
    ContextPages pages;
    pages.pageUrls.push_back(url);
    if (!resolveContextPages(pages)) {
        m_pageRetryAt = now + kLookupRetryMs;
        log("connect: the next page of the context didn't load, again in " + std::to_string(kLookupRetryMs) + " ms");
        return;
    }
    if (pages.nextPageUrl == url)
        pages.nextPageUrl.clear();
    m_nextPageUrl = pages.nextPageUrl;
    size_t before = m_context.size();
    for (auto& track : pages.tracks) {
        if (m_context.size() >= kMaxContextTracks)
            break;
        m_context.push_back(track);
        m_order.push_back(m_context.size() - 1);
    }
    if (m_context.size() != before) {
        updateQueueState();
        markDirty();
        changed();
    }
}

std::vector<ContextTrack> ConnectDevice::window() const
{
    std::vector<ContextTrack> out;
    if (m_state.track.uri.empty())
        return out;
    size_t prevFrom = m_state.prevTracks.size() > kWindowBefore ? m_state.prevTracks.size() - kWindowBefore : 0;
    for (size_t i = prevFrom; i < m_state.prevTracks.size(); ++i)
        out.push_back(m_state.prevTracks[i]);
    out.push_back(m_state.track);
    for (size_t i = 0; i < m_state.nextTracks.size() && i < kWindowAfter; ++i)
        out.push_back(m_state.nextTracks[i]);
    return out;
}

const TrackInfo* ConnectDevice::trackInfo(const std::string& uri) const
{
    auto found = m_tracks.find(uri);
    return found == m_tracks.end() ? nullptr : &found->second;
}

bool ConnectDevice::liked(const std::string& uri) const
{
    auto found = m_liked.find(uri);
    return found != m_liked.end() && found->second;
}

std::vector<ClusterDevice> ConnectDevice::devices() const
{
    return m_devices;
}

uint64_t ConnectDevice::windowSignature() const
{
    uint64_t hash = 1469598103934665603ull;
    auto add = [&](const std::string& text) {
        for (char c : text)
            hash = (hash ^ static_cast<uint8_t>(c)) * 1099511628211ull;
        hash = (hash ^ 0xff) * 1099511628211ull;
    };
    if (m_state.track.uri.empty())
        return hash;
    size_t prevFrom = m_state.prevTracks.size() > kWindowBefore ? m_state.prevTracks.size() - kWindowBefore : 0;
    for (size_t i = prevFrom; i < m_state.prevTracks.size(); ++i)
        add(m_state.prevTracks[i].uri);
    add(m_state.track.uri);
    for (size_t i = 0; i < m_state.nextTracks.size() && i < kWindowAfter; ++i)
        add(m_state.nextTracks[i].uri);
    add(m_remoteTrackUri);
    return hash;
}

void ConnectDevice::ensureMetadata()
{
    uint64_t signature = windowSignature();
    if (m_metadataSettled && signature == m_metadataSignature)
        return;
    uint64_t now = m_parts.clock.monotonicMs();
    std::vector<std::string> wanted;
    bool waiting = false;
    auto items = window();
    if (!m_remoteTrackUri.empty()) {
        ContextTrack remote;
        remote.uri = m_remoteTrackUri;
        items.push_back(remote);
    }
    for (auto& track : items) {
        if (!isPlayableUri(track.uri) || m_tracks.count(track.uri) || m_metadataTries[track.uri] >= 2)
            continue;
        auto later = m_metadataRetryAt.find(track.uri);
        if (later != m_metadataRetryAt.end() && now < later->second) {
            waiting = true;
            continue;
        }
        if (std::find(wanted.begin(), wanted.end(), track.uri) == wanted.end())
            wanted.push_back(track.uri);
        if (wanted.size() >= kMaxMetadataBatch)
            break;
    }
    if (wanted.empty()) {
        m_metadataSettled = !waiting;
        m_metadataSignature = signature;
        return;
    }
    m_metadataSettled = false;
    auto result = m_spclient.extendedMetadata(wanted);
    auto later = [&] {
        for (auto& uri : wanted)
            m_metadataRetryAt[uri] = now + kLookupRetryMs;
    };
    if (!result.ok()) {
        later();
        return;
    }
    std::vector<TrackInfo> tracks;
    if (!parseExtendedMetadataResponse(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), tracks)) {
        log("connect: metadata that doesn't parse, " + std::to_string(result.body.size()) + " bytes");
        later();
        return;
    }
    for (auto& uri : wanted)
        ++m_metadataTries[uri];
    if (m_tracks.size() + tracks.size() > kMaxTrackInfos) {
        auto keep = window();
        for (auto it = m_tracks.begin(); it != m_tracks.end();) {
            bool inWindow = it->first == m_remoteTrackUri
                || std::any_of(keep.begin(), keep.end(), [&](const ContextTrack& track) { return track.uri == it->first; });
            it = inWindow ? std::next(it) : m_tracks.erase(it);
        }
        m_metadataTries.clear();
        m_metadataRetryAt.clear();
    }
    for (auto& track : tracks)
        m_tracks[track.uri] = track;
    if (const TrackInfo* info = trackInfo(m_state.track.uri)) {
        if (m_state.durationMs != info->durationMs) {
            m_state.durationMs = info->durationMs;
            markDirty();
        }
    }
    if (!tracks.empty())
        changed();
}

void ConnectDevice::ensureLiked()
{
    if (m_tokens.userName().empty())
        return;
    uint64_t signature = windowSignature();
    if (m_likedSettled && signature == m_likedSignature)
        return;
    uint64_t now = m_parts.clock.monotonicMs();
    std::vector<std::string> wanted;
    bool waiting = false;
    // A new current song is asked again even with an answer kept, since the phone may have liked or
    // unliked it since. The kept answer stays until the new one lands.
    const std::string& current = m_state.track.uri;
    bool askCurrent = isSpotifyUri(current, "track") && current != m_likedCheckedUri;
    for (auto& track : window()) {
        if (!isSpotifyUri(track.uri, "track") || (m_liked.count(track.uri) && !(askCurrent && track.uri == current)))
            continue;
        auto later = m_likedRetryAt.find(track.uri);
        if (later != m_likedRetryAt.end() && now < later->second) {
            waiting = true;
            continue;
        }
        if (std::find(wanted.begin(), wanted.end(), track.uri) == wanted.end())
            wanted.push_back(track.uri);
    }
    if (wanted.empty()) {
        m_likedSettled = !waiting;
        m_likedSignature = signature;
        return;
    }
    m_likedSettled = false;
    auto result = m_spclient.collectionContains(encodeCollectionContains(m_tokens.userName(), kLikedSongsSet, wanted));
    std::vector<bool> found;
    if (!result.ok() || !parseCollectionContains(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), found)
        || found.size() != wanted.size()) {
        for (auto& uri : wanted)
            m_likedRetryAt[uri] = now + kLookupRetryMs;
        return;
    }
    if (m_liked.size() > kMaxTrackInfos) {
        m_liked.clear();
        m_likedRetryAt.clear();
    }
    for (size_t i = 0; i < wanted.size(); ++i) {
        m_liked[wanted[i]] = found[i];
        if (wanted[i] == current)
            m_likedCheckedUri = current;
    }
    changed();
}

void ConnectDevice::markDirty(bool now)
{
    m_putDirty = true;
    if (now)
        m_nextPutAt = 0;
}

void ConnectDevice::flushPut()
{
    if (!m_putDirty || m_registerPending)
        return;
    uint64_t now = m_parts.clock.monotonicMs();
    if (now < m_nextPutAt || now < m_putBlockedUntil)
        return;
    m_putDirty = false;
    m_nextPutAt = now + kPutMinIntervalMs;
    putState(PutReason::PlayerStateChanged);
}

int ConnectDevice::putsWith(PutReason reason) const
{
    auto found = m_putsByReason.find(static_cast<uint32_t>(reason));
    return found == m_putsByReason.end() ? 0 : found->second;
}

bool ConnectDevice::putState(PutReason reason)
{
    const std::string& connection = m_dealer.connectionId();
    if (connection.empty())
        return false;
    if (m_state.playing) {
        m_state.positionMs = m_parts.player.position();
        m_state.positionAt = m_parts.clock.unixMs();
    } else if (!m_state.positionAt)
        m_state.positionAt = m_parts.clock.unixMs();
    uint64_t mono = m_parts.clock.monotonicMs();
    if (!m_positionLogAt || mono >= m_positionLogAt) {
        m_positionLogAt = mono + kPositionLogMs;
        log("state: position " + std::to_string(m_state.positionMs) + " ms as of " + std::to_string(m_state.positionAt) + " ms, offset applied "
            + std::to_string(m_parts.clock.unixOffsetMs()));
    }
    PutStateFields fields;
    fields.reason = reason;
    fields.lastCommandDevice = m_lastCommandDevice;
    fields.lastCommandId = m_lastCommandId;
    fields.clientTimestamp = m_parts.clock.unixMs();
    DeviceDescription device;
    device.name = m_options.deviceName;
    device.deviceId = m_options.deviceId;
    device.clientId = m_options.clientId;
    device.softwareVersion = m_options.softwareVersion;
    device.gzipPushes = m_options.gzipPushes;
    device.videoTypes = m_options.videoTypes;
    auto body = encodePutStateRequest(device, m_state, fields);
    ++m_puts;
    ++m_putsByReason[static_cast<uint32_t>(reason)];
    auto result = m_spclient.putState(m_options.deviceId, connection, body);
    if (result.ok()) {
        if (m_putRefusals >= kPutRefusalsBeforeNotice)
            m_notice.clear();
        m_putRefusals = 0;
        Cluster cluster;
        if (!result.body.empty() && parseCluster(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), cluster))
            takeDevices(cluster);
        return true;
    }
    uint64_t now = m_parts.clock.monotonicMs();
    if (result.status == 429) {
        uint32_t wait = retryAfterMs(result.header("Retry-After"));
        log("connect: the state PUT was rate limited, again in " + std::to_string(wait) + " ms");
        m_putBlockedUntil = now + wait;
        if (reason == PutReason::PlayerStateChanged)
            m_putDirty = true;
    } else if (result.status == 0 || result.status >= 500) {
        m_putBlockedUntil = now + 1000;
        if (reason == PutReason::PlayerStateChanged)
            m_putDirty = true;
    } else {
        // A 4xx answer's body is the service's error text: printable characters only, cut short.
        std::string text;
        for (char c : result.body.substr(0, 160))
            text += c >= 32 && c < 127 ? c : '.';
        log("connect: the state PUT was refused with " + std::to_string(result.status) + ": " + text);
        if (reason == PutReason::NewDevice && ++m_putRefusals >= kPutRefusalsBeforeNotice) {
            m_notice = "Spotify refused this device (status " + std::to_string(result.status) + ")";
            m_putBlockedUntil = now + 10000;
            changed();
        }
    }
    return false;
}

bool ConnectDevice::playCommand(const JsonValue& command)
{
    if (m_probe.keysOn()) {
        size_t seen = 0;
        for (auto& page : command["context"]["pages"].items()) {
            for (auto& track : page["tracks"].items()) {
                if (++seen > kMaxContextTracks)
                    break;
                m_probe.jsonTrackKeys("play command context track", std::string(), track["metadata"]);
            }
        }
        m_probe.jsonTrackKeys("play command track", command["track"]["uri"].string(), command["track"]["metadata"]);
    }
    ContextPages pages;
    if (!readContextJson(command["context"], pages))
        return false;
    const JsonValue& options = command["options"];
    const JsonValue& skipTo = options["skip_to"];
    if (pages.tracks.empty())
        resolveContextPages(pages);
    if (pages.tracks.empty()) {
        log("connect: play with a context that has no tracks");
        return false;
    }
    becomeActive();
    const JsonValue& override = options["player_options_override"];
    if (override.has("shuffling_context"))
        m_state.shuffle = override["shuffling_context"].boolean();
    if (override.has("repeating_context"))
        m_state.repeatContext = override["repeating_context"].boolean();
    if (override.has("repeating_track"))
        m_state.repeatTrack = override["repeating_track"].boolean();
    const JsonValue& origin = command["play_origin"];
    m_state.origin = PlayOrigin();
    m_state.origin.featureIdentifier = origin["feature_identifier"].string();
    m_state.origin.featureVersion = origin["feature_version"].string();
    m_state.origin.viewUri = origin["view_uri"].string();
    m_state.origin.referrerIdentifier = origin["referrer_identifier"].string();
    m_state.origin.deviceIdentifier = origin["device_identifier"].string();
    m_state.contextUri = pages.uri;
    m_state.contextUrl = pages.url;
    loadContext(pages, skipTo["track_uid"].string(), skipTo["track_uri"].string(), skipTo["track_index"].integer(-1));
    loadCurrent(std::max<int64_t>(options["seek_to"].integer(0), 0), !options["initially_paused"].boolean());
    return true;
}

bool ConnectDevice::updateContext(const JsonValue& command)
{
    if (!m_state.active || command["context"]["uri"].string() != m_state.contextUri)
        return false;
    if (!m_options.updateContext || m_playingFromQueue)
        return true;
    ContextPages pages;
    readContextJson(command["context"], pages);
    if (pages.tracks.empty())
        pages.uri = m_state.contextUri;
    if (pages.tracks.empty() && !resolveContextPages(pages)) {
        log("connect: update_context with no tracks and nothing to resolve, kept as it was");
        return true;
    }
    auto holds = [&](const ContextTrack& track) {
        return std::any_of(pages.tracks.begin(), pages.tracks.end(), [&](const ContextTrack& item) {
            return !track.uid.empty() ? item.uid == track.uid : item.uri == track.uri;
        });
    };
    if (!holds(m_state.track)) {
        log("connect: update_context without the playing track, kept as it was");
        return true;
    }
    loadContext(pages, m_state.track.uid, m_state.track.uri, -1);
    m_preloadedFor.clear();
    log("connect: update_context merged, " + std::to_string(m_context.size()) + " tracks");
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::skipNext(const JsonValue& command)
{
    if (!m_state.active)
        return false;
    ContextTrack wanted;
    if (readTrackJson(command["track"], wanted)) {
        for (size_t i = 0; i < m_queue.size(); ++i) {
            const ContextTrack& track = m_queue[i];
            if ((!wanted.uid.empty() && track.uid == wanted.uid) || (wanted.uid.empty() && track.uri == wanted.uri)) {
                // The queued ones before it go, and the context goes on after it from where it was.
                writeResumePoint(true);
                m_state.track = track;
                m_queue.erase(m_queue.begin(), m_queue.begin() + static_cast<std::ptrdiff_t>(i) + 1);
                if (!m_order.empty())
                    m_playingFromQueue = true;
                updateQueueState();
                loadCurrent(0, true);
                return true;
            }
        }
        for (size_t i = 0; i < m_order.size(); ++i) {
            const ContextTrack& track = m_context[m_order[i]];
            if ((!wanted.uid.empty() && track.uid == wanted.uid) || (wanted.uid.empty() && track.uri == wanted.uri)) {
                m_orderAt = i;
                m_playingFromQueue = false;
                m_outsideContext = false;
                m_state.track = track;
                m_state.index = static_cast<uint32_t>(m_order[i]);
                updateQueueState();
                loadCurrent(0, true);
                return true;
            }
        }
    }
    return advance(false);
}

bool ConnectDevice::addToQueue(const JsonValue& command)
{
    if (!m_state.active)
        return false;
    ContextTrack track;
    if (!readTrackJson(command["track"], track) || m_queue.size() >= kMaxNextTracks)
        return false;
    track.provider = "queue";
    // add_to_queue carries no uid, and the page names queue entries by one.
    if (track.uid.empty())
        track.uid = "q" + newId().substr(0, 15);
    m_queue.push_back(track);
    updateQueueState();
    return true;
}

bool ConnectDevice::setQueue(const JsonValue& command)
{
    if (!m_state.active)
        return false;
    // The phone's whole list after the current track: queued ones first, then the context's. The
    // context's entries say the order the context goes on in; the ones it showed and left out are
    // taken out of the order, and those past what it showed stay after. A list with no context
    // entries takes out every one it showed.
    std::vector<ContextTrack> queued;
    std::vector<ContextTrack> context;
    for (auto& item : command["next_tracks"].items()) {
        ContextTrack track;
        if (!readTrackJson(item, track))
            continue;
        if (track.provider == "queue") {
            if (queued.size() < kMaxNextTracks)
                queued.push_back(track);
        } else if (context.size() < kMaxNextTracks)
            context.push_back(track);
    }
    m_queue = queued;
    size_t at = nextOrderAt();
    if (command["next_tracks"].isArray() && at <= m_order.size()) {
        auto find = [this, at](const ContextTrack& track) -> long {
            for (size_t i = at; i < m_order.size(); ++i) {
                const ContextTrack& in = m_context[m_order[i]];
                if (!track.uid.empty() ? in.uid == track.uid : in.uri == track.uri)
                    return static_cast<long>(m_order[i]);
            }
            return -1;
        };
        std::vector<size_t> listed;
        for (auto& track : context) {
            long index = find(track);
            if (index >= 0 && std::find(listed.begin(), listed.end(), static_cast<size_t>(index)) == listed.end())
                listed.push_back(static_cast<size_t>(index));
        }
        std::vector<size_t> shown;
        for (auto& track : m_state.nextTracks) {
            if (track.provider == "queue")
                continue;
            long index = find(track);
            if (index >= 0)
                shown.push_back(static_cast<size_t>(index));
        }
        std::vector<size_t> order(m_order.begin(), m_order.begin() + static_cast<std::ptrdiff_t>(at));
        order.insert(order.end(), listed.begin(), listed.end());
        size_t dropped = 0;
        for (size_t i = at; i < m_order.size(); ++i) {
            size_t index = m_order[i];
            if (std::find(listed.begin(), listed.end(), index) != listed.end())
                continue;
            if (std::find(shown.begin(), shown.end(), index) != shown.end()) {
                ++dropped;
                continue;
            }
            order.push_back(index);
        }
        if (order != m_order)
            log("connect: set_queue reordered the context, " + std::to_string(dropped) + " taken out");
        m_order = std::move(order);
    }
    updateQueueState();
    return true;
}

size_t ConnectDevice::nextOrderAt() const
{
    // The same as updateQueueState's start of the next tracks.
    size_t until = m_playingFromQueue ? m_orderAt + 1 : m_orderAt;
    if (m_playingFromQueue && m_outsideContext && m_order.size())
        until = 0;
    return m_playingFromQueue ? until : m_orderAt + 1;
}

bool ConnectDevice::setSleepTimerCommand(const JsonValue& command)
{
    if (!m_state.active)
        return false;
    // go-librespot's shape: timer_type {type: duration, end_of_track or clear, duration_s}.
    const JsonValue& timer = command["timer_type"];
    std::string type = timer["type"].string();
    int64_t seconds = timer["duration_s"].integer(0);
    if (type == "duration" && seconds > 0 && seconds <= 24 * 3600) {
        m_state.sleep = PlayerState::Sleep::At;
        m_state.sleepAt = m_parts.clock.unixMs() + static_cast<uint64_t>(seconds) * 1000;
        // Nearest whole minute, at least one, so a relay a second either side of the page's
        // minutes shows the same number.
        m_sleepMinutes = std::max(1, static_cast<int>((seconds + 30) / 60));
        log("connect: the sleep timer pauses in " + std::to_string(seconds) + " s");
    } else if (type == "end_of_track") {
        m_state.sleep = PlayerState::Sleep::EndOfTrack;
        m_sleepMinutes = 0;
        log("connect: the sleep timer pauses at the end of the track");
    } else {
        if (!type.empty() && type != "clear")
            log("connect: a sleep timer of a kind I don't know, " + shortName(type) + ", taken as off");
        m_state.sleep = PlayerState::Sleep::None;
        m_sleepMinutes = 0;
        log("connect: the sleep timer is off");
    }
    markDirty(true);
    changed();
    return true;
}

void ConnectDevice::checkSleep()
{
    if (m_state.sleep != PlayerState::Sleep::At || m_parts.clock.unixMs() < m_state.sleepAt)
        return;
    m_state.sleep = PlayerState::Sleep::None;
    m_sleepMinutes = 0;
    log("connect: the sleep timer ran out, pausing");
    if (!pause()) {
        markDirty(true);
        changed();
    }
}

int64_t ConnectDevice::sleepAt() const
{
    switch (m_state.sleep) {
    case PlayerState::Sleep::None: return 0;
    case PlayerState::Sleep::EndOfTrack: return -1;
    case PlayerState::Sleep::At: return static_cast<int64_t>(m_state.sleepAt);
    }
    return 0;
}

void ConnectDevice::readResumePoints()
{
    uint64_t now = m_parts.clock.monotonicMs();
    if (m_tokens.userName().empty() || (m_resumeRead && now < m_resumeReadAt + kResumeRefreshMs))
        return;
    if (!m_resumeRead && m_resumeReadAt && now < m_resumeReadAt + 30000)
        return;
    m_resumeReadAt = now;
    std::map<std::string, int64_t> points;
    std::string token;
    int pages = 0;
    do {
        auto body = encodeListCurrentStates(m_tokens.userName(), kResumePageSize, token);
        auto result = m_spclient.request("POST", "/herodotus/spotify.resumption.v1.CurrentStateService/ListCurrentStates",
            std::string(body.begin(), body.end()), "application/x-protobuf", { { "Accept", "application/x-protobuf" } });
        if (!result.ok()) {
            log("connect: resume points answered " + std::to_string(result.status) + ", episodes start from the top");
            return;
        }
        std::vector<ResumePointEntry> entries;
        if (!parseListCurrentStates(reinterpret_cast<const uint8_t*>(result.body.data()), result.body.size(), entries, token,
                kMaxResumePoints - points.size())) {
            log("connect: resume points that don't parse, " + std::to_string(result.body.size()) + " bytes");
            return;
        }
        for (auto& entry : entries)
            points[entry.uri] = entry.finished ? 0 : entry.positionMs;
    } while (!token.empty() && ++pages < 3 && points.size() < kMaxResumePoints);
    m_resumePoints = std::move(points);
    m_resumeRead = true;
    log("connect: " + std::to_string(m_resumePoints.size()) + " episode resume points");
}

void ConnectDevice::writeResumePoint(bool force)
{
    if (!m_state.active || !m_state.playing || !isSpotifyUri(m_state.track.uri, "episode") || m_tokens.userName().empty())
        return;
    uint64_t now = m_parts.clock.monotonicMs();
    if (!force && (m_state.paused || now < m_resumeWrittenAt + kResumeWriteEveryMs))
        return;
    int64_t at = m_parts.player.position();
    if (at <= 0 || (m_resumeWrittenFor == m_state.track.uri && std::llabs(at - m_resumeWrittenMs) < 2000))
        return;
    m_resumeWrittenAt = now;
    m_resumeWrittenFor = m_state.track.uri;
    m_resumeWrittenMs = at;
    m_resumePoints[m_state.track.uri] = at;
    ++m_resumeWrites;
    auto body = encodeCreateResumePoint(m_tokens.userName(), m_state.track.uri, at, m_parts.clock.unixMs());
    auto result = m_spclient.request("POST", "/herodotus/spotify.resumption.v1.ResumePointRevisionService/CreateResumePointRevision",
        std::string(body.begin(), body.end()), "application/x-protobuf", { { "Accept", "application/x-protobuf" } });
    log("connect: the episode's resume point at " + std::to_string(at / 1000) + " s went to the account, " + std::to_string(result.status));
}

bool ConnectDevice::setOptions(const JsonValue& command)
{
    if (!m_state.active)
        return false;
    if (command.has("shuffling_context"))
        setShuffle(command["shuffling_context"].boolean());
    if (command.has("repeating_context"))
        m_state.repeatContext = command["repeating_context"].boolean();
    if (command.has("repeating_track"))
        m_state.repeatTrack = command["repeating_track"].boolean();
    return true;
}

int64_t ConnectDevice::position()
{
    return m_state.playing ? m_parts.player.position() : m_state.positionMs;
}

bool ConnectDevice::play()
{
    if (!m_state.active || m_state.track.uri.empty())
        return false;
    m_skipsInRow = 0;
    m_homePaused = false;
    // A track that couldn't play is skipped again from here.
    m_failedPlayback.clear();
    if (!m_state.playing || m_reloadOnPlay) {
        m_reloadOnPlay = false;
        m_notice.clear();
        loadCurrent(m_state.positionMs, true);
    } else {
        m_parts.player.play();
        m_state.paused = false;
        m_state.positionMs = m_parts.player.position();
        m_state.positionAt = m_parts.clock.unixMs();
    }
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::pause()
{
    if (!m_state.active || !m_state.playing)
        return false;
    m_parts.player.pause();
    m_state.paused = true;
    m_state.positionMs = m_parts.player.position();
    m_state.positionAt = m_parts.clock.unixMs();
    writeResumePoint(true);
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::seek(int64_t positionMs)
{
    if (!m_state.active || !m_state.playing)
        return false;
    if (m_state.durationMs && positionMs > m_state.durationMs)
        positionMs = m_state.durationMs;
    m_parts.player.seek(positionMs);
    m_state.positionMs = positionMs;
    m_state.positionAt = m_parts.clock.unixMs();
    ++m_positionSerial;
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::next()
{
    return advance(false);
}

bool ConnectDevice::previous()
{
    if (!m_state.active || m_state.track.uri.empty())
        return false;
    if (m_parts.player.position() > kRestartThresholdMs || m_order.empty())
        return seek(0);
    if (m_playingFromQueue) {
        m_playingFromQueue = false;
        m_outsideContext = false;
    } else if (m_orderAt > 0)
        --m_orderAt;
    else if (m_state.repeatContext)
        m_orderAt = m_order.size() - 1;
    else
        return seek(0);
    m_state.track = m_context[m_order[m_orderAt]];
    m_state.index = static_cast<uint32_t>(m_order[m_orderAt]);
    updateQueueState();
    loadCurrent(0, !m_state.paused || !m_state.playing);
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::setShuffle(bool on)
{
    if (!m_state.active)
        return false;
    if (m_state.shuffle != on) {
        m_state.shuffle = on;
        if (!m_playingFromQueue) {
            buildOrder(true);
            if (!on) {
                for (size_t i = 0; i < m_order.size(); ++i) {
                    if (m_context[m_order[i]].uri == m_state.track.uri && m_context[m_order[i]].uid == m_state.track.uid)
                        m_orderAt = i;
                }
            }
            updateQueueState();
        }
    }
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::setRepeat(const std::string& mode)
{
    if (!m_state.active)
        return false;
    if (mode == "off") {
        m_state.repeatContext = false;
        m_state.repeatTrack = false;
    } else if (mode == "context") {
        m_state.repeatContext = true;
        m_state.repeatTrack = false;
    } else if (mode == "track") {
        m_state.repeatContext = true;
        m_state.repeatTrack = true;
    } else
        return false;
    markDirty();
    changed();
    return true;
}

bool ConnectDevice::like(const std::string& uri, bool on)
{
    const char* set = nullptr;
    if (isSpotifyUri(uri, "track") || isSpotifyUri(uri, "album"))
        set = kLikedSongsSet;
    else if (isSpotifyUri(uri, "artist"))
        set = "artist";
    else if (isSpotifyUri(uri, "show"))
        set = "show";
    if (m_status != Status::Ready || !set || m_tokens.userName().empty())
        return false;
    auto body = encodeCollectionWrite(m_tokens.userName(), set, uri, !on, static_cast<int64_t>(m_parts.clock.unixMs() / 1000));
    auto result = m_spclient.collectionWrite(body);
    if (!result.ok())
        return false;
    m_liked[uri] = on;
    changed();
    return true;
}

std::vector<std::string> ConnectDevice::likedUris() const
{
    std::vector<std::string> out;
    for (auto& entry : m_liked) {
        if (entry.second && out.size() < kMaxLikedUris)
            out.push_back(entry.first);
    }
    return out;
}

namespace {

void appendJsonField(std::string& out, const char* name, const std::string& value)
{
    out += '"';
    out += name;
    out += "\":";
    jsonAppendString(out, value);
}

} // namespace

bool ConnectDevice::playFromPage(const std::string& contextUri, const std::string& trackUri)
{
    if (m_status != Status::Ready || contextUri.compare(0, 8, "spotify:") != 0)
        return false;
    std::string json = "{\"command\":{\"endpoint\":\"play\",\"context\":{";
    appendJsonField(json, "uri", contextUri);
    json += ',';
    appendJsonField(json, "url", "context://" + contextUri);
    json += "},\"play_origin\":{";
    appendJsonField(json, "feature_identifier", "wiiu_connect");
    json += ',';
    appendJsonField(json, "feature_version", m_options.softwareVersion);
    json += ',';
    appendJsonField(json, "device_identifier", m_options.deviceId);
    json += "},\"options\":{";
    if (!trackUri.empty()) {
        json += "\"skip_to\":{";
        appendJsonField(json, "track_uri", trackUri);
        json += "},";
    }
    json += "\"player_options_override\":{}}}}";
    return sendOwnCommand("play", json);
}

bool ConnectDevice::queueFromPage(const std::string& trackUri)
{
    if (m_status != Status::Ready || !m_state.active || !isPlayableUri(trackUri))
        return false;
    std::string json = "{\"command\":{\"endpoint\":\"add_to_queue\",\"track\":{";
    appendJsonField(json, "uri", trackUri);
    json += ",\"provider\":\"queue\"}}}";
    return sendOwnCommand("add_to_queue", json);
}

void ConnectDevice::settleOwnCommand()
{
    if (!m_ownEndpoint.empty())
        applyOwnCommand("a newer one came from the page", true);
}

bool ConnectDevice::sendQueue(const std::vector<ContextTrack>& next, const char* what)
{
    std::string json = "{\"command\":{\"endpoint\":\"set_queue\",\"next_tracks\":[";
    for (size_t i = 0; i < next.size(); ++i) {
        json += i ? ",{" : "{";
        appendJsonField(json, "uri", next[i].uri);
        json += ',';
        appendJsonField(json, "uid", next[i].uid);
        json += ',';
        appendJsonField(json, "provider", next[i].provider);
        json += '}';
    }
    json += "],\"prev_tracks\":[";
    for (size_t i = 0; i < m_state.prevTracks.size(); ++i) {
        json += i ? ",{" : "{";
        appendJsonField(json, "uri", m_state.prevTracks[i].uri);
        json += ',';
        appendJsonField(json, "uid", m_state.prevTracks[i].uid);
        json += ',';
        appendJsonField(json, "provider", m_state.prevTracks[i].provider);
        json += '}';
    }
    json += "],";
    appendJsonField(json, "queue_revision", m_state.queueRevision);
    json += "}}";
    log(std::string("connect: the page ") + what + ", set_queue with " + std::to_string(next.size()) + " next tracks");
    return sendOwnCommand("set_queue", json);
}

bool ConnectDevice::removeFromQueue(const std::string& uid)
{
    if (m_status != Status::Ready || !m_state.active || uid.empty())
        return false;
    settleOwnCommand();
    std::vector<ContextTrack> next = m_state.nextTracks;
    auto found = std::find_if(next.begin(), next.end(), [&](const ContextTrack& track) { return track.uid == uid; });
    if (found == next.end())
        return false;
    next.erase(found);
    return sendQueue(next, "took an entry out of the queue");
}

bool ConnectDevice::moveInQueue(const std::string& uid, int places)
{
    if (m_status != Status::Ready || !m_state.active || uid.empty() || places == 0)
        return false;
    settleOwnCommand();
    std::vector<ContextTrack> next = m_state.nextTracks;
    auto found = std::find_if(next.begin(), next.end(), [&](const ContextTrack& track) { return track.uid == uid; });
    if (found == next.end())
        return false;
    bool queued = found->provider == "queue";
    // The entries of its own kind, by where they are in next.
    std::vector<size_t> same;
    for (size_t i = 0; i < next.size(); ++i) {
        if ((next[i].provider == "queue") == queued)
            same.push_back(i);
    }
    size_t from = static_cast<size_t>(std::find(same.begin(), same.end(), static_cast<size_t>(found - next.begin())) - same.begin());
    long to = static_cast<long>(from) + places;
    to = std::max(0L, std::min(to, static_cast<long>(same.size()) - 1));
    if (static_cast<size_t>(to) == from)
        return false;
    std::vector<ContextTrack> group;
    for (size_t index : same)
        group.push_back(next[index]);
    ContextTrack moving = group[from];
    group.erase(group.begin() + static_cast<std::ptrdiff_t>(from));
    group.insert(group.begin() + to, moving);
    for (size_t i = 0; i < same.size(); ++i)
        next[same[i]] = group[i];
    return sendQueue(next, places < 0 ? "moved an entry up" : "moved an entry down");
}

bool ConnectDevice::clearQueue()
{
    if (m_status != Status::Ready || !m_state.active)
        return false;
    settleOwnCommand();
    std::vector<ContextTrack> next;
    for (auto& track : m_state.nextTracks) {
        if (track.provider != "queue")
            next.push_back(track);
    }
    if (next.size() == m_state.nextTracks.size())
        return false;
    return sendQueue(next, "cleared the queue");
}

bool ConnectDevice::playNextFromPage(const std::string& uri)
{
    if (m_status != Status::Ready || !m_state.active || !isPlayableUri(uri))
        return false;
    settleOwnCommand();
    ContextTrack track;
    track.uri = uri;
    track.uid = "q" + newId().substr(0, 15);
    track.provider = "queue";
    std::vector<ContextTrack> next = m_state.nextTracks;
    next.insert(next.begin(), track);
    if (next.size() > kMaxNextTracks)
        next.resize(kMaxNextTracks);
    return sendQueue(next, "put a track first in the queue");
}

bool ConnectDevice::playQueued(const std::string& uid)
{
    if (m_status != Status::Ready || !m_state.active || uid.empty())
        return false;
    settleOwnCommand();
    auto found = std::find_if(m_state.nextTracks.begin(), m_state.nextTracks.end(), [&](const ContextTrack& track) { return track.uid == uid; });
    if (found == m_state.nextTracks.end())
        return false;
    std::string json = "{\"command\":{\"endpoint\":\"skip_next\",\"track\":{";
    appendJsonField(json, "uri", found->uri);
    json += ',';
    appendJsonField(json, "uid", found->uid);
    json += ',';
    appendJsonField(json, "provider", found->provider);
    json += "}}}";
    return sendOwnCommand("skip_next", json);
}

bool ConnectDevice::transferTo(const std::string& deviceId)
{
    if (m_status != Status::Ready)
        return false;
    std::string from;
    std::string to;
    if (deviceId.empty() || deviceId == m_options.deviceId) {
        if (m_state.active || m_activeDeviceId.empty() || m_activeDeviceId == m_options.deviceId)
            return false;
        from = m_activeDeviceId;
        to = m_options.deviceId;
    } else {
        bool known = std::any_of(m_devices.begin(), m_devices.end(), [&](const ClusterDevice& device) { return device.id == deviceId; });
        if (!known)
            return false;
        from = m_state.active || m_activeDeviceId.empty() ? m_options.deviceId : m_activeDeviceId;
        to = deviceId;
    }
    ++m_transfersAsked;
    // The same body librespot's SpClient::transfer sends: carry on from where it was, paused or not.
    std::string body = "{\"transfer_options\":{\"restore_paused\":\"restore\"}}";
    auto result = m_spclient.request("POST", "/connect-state/v1/connect/transfer/from/" + from + "/to/" + to, body, "application/json");
    bool here = to == m_options.deviceId;
    log(std::string("connect: asked connect-state to move playback ") + (here ? "here" : "to another device") + ", "
        + std::to_string(result.status));
    // A 410 for a move here comes when the transfer is already on its way over the dealer, so it
    // counts as taken like a 200 does.
    bool taken = result.ok() || (here && result.status == 410);
    if (taken && here && !m_state.active) {
        m_transferWaiting = true;
        m_transferDeadline = m_parts.clock.monotonicMs() + kTransferArriveMs;
    }
    return taken;
}

bool ConnectDevice::setSleepTimer(int minutes)
{
    if (m_status != Status::Ready || !m_state.active || minutes < -1 || minutes > 180)
        return false;
    std::string json = "{\"command\":{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{";
    if (minutes > 0)
        json += "\"type\":\"duration\",\"duration_s\":" + std::to_string(minutes * 60);
    else
        json += minutes < 0 ? "\"type\":\"end_of_track\"" : "\"type\":\"clear\"";
    json += "}}}";
    bool sent = sendOwnCommand("set_sleep_timer", json);
    // The minutes the page picked, which the dealer's rounding of duration_s keeps.
    if (sent && minutes > 0)
        m_sleepMinutes = minutes;
    return sent;
}

bool ConnectDevice::sendOwnCommand(const std::string& endpoint, const std::string& json)
{
    // One at a time: a command still waiting is applied here first, so the order holds.
    if (!m_ownEndpoint.empty())
        applyOwnCommand("a newer one came from the page", true);
    m_ownEndpoint = endpoint;
    m_ownJson = json;
    JsonValue root;
    m_ownKey = parseJson(json, root) ? commandKey(root["command"]) : endpoint + '|';
    ++m_ownSent;
    const std::string& id = m_options.deviceId;
    auto result = m_spclient.request("POST", "/connect-state/v1/player/command/from/" + id + "/to/" + id, json, "application/json");
    if (!result.ok()) {
        applyOwnCommand(result.status ? "connect-state refused it" : "connect-state didn't answer", false);
        return !m_ownApplyFailed;
    }
    m_ownDeadline = m_parts.clock.monotonicMs() + kOwnCommandRelayMs;
    log("connect: the page's " + shortName(endpoint) + " went to connect-state, waiting for it over the dealer");
    return true;
}

// later is true when the page's call has already returned, so a refusal goes to ownCommandFailed.
void ConnectDevice::applyOwnCommand(const char* why, bool later)
{
    std::string endpoint = std::exchange(m_ownEndpoint, std::string());
    std::string key = std::exchange(m_ownKey, std::string());
    std::string json = std::exchange(m_ownJson, std::string());
    JsonValue root;
    m_ownApplyFailed = true;
    if (endpoint.empty() || !parseJson(json, root))
        return;
    ++m_ownApplied;
    bool applied = applyCommand(endpoint, root["command"]);
    // Only a command that took here stands in for its late relay; one that didn't is applied when
    // its relay comes.
    if (later && applied) {
        m_late.emplace_back(key, m_parts.clock.monotonicMs() + kOwnCommandLateMs);
        if (m_late.size() > kOwnCommandsLate)
            m_late.erase(m_late.begin());
    }
    m_ownApplyFailed = !applied;
    log("connect: the page's " + shortName(endpoint) + " applied here, " + why + (applied ? "" : ", and refused"));
    if (!applied && later && m_callbacks.ownCommandFailed)
        m_callbacks.ownCommandFailed(m_status != Status::Ready ? "offline" : endpoint == "play" || endpoint == "add_to_queue" ? "not-playable" : "unknown");
    if (applied) {
        ++m_commandsApplied;
        m_lastCommandDevice = m_options.deviceId;
        m_lastCommandId = 0;
        markDirty(endpoint == "play");
        changed();
    }
}

void ConnectDevice::checkTransferArrived()
{
    if (!m_transferWaiting)
        return;
    if (m_state.active) {
        m_transferWaiting = false;
        return;
    }
    if (m_parts.clock.monotonicMs() < m_transferDeadline)
        return;
    m_transferWaiting = false;
    log("connect: the transfer here didn't arrive over the dealer in " + std::to_string(kTransferArriveMs / 1000) + " s");
    if (m_callbacks.transferFailed)
        m_callbacks.transferFailed("no-device");
}

void ConnectDevice::checkOwnCommand()
{
    if (!m_ownEndpoint.empty() && m_parts.clock.monotonicMs() >= m_ownDeadline)
        applyOwnCommand("it didn't come back in time", true);
}

} // namespace App
