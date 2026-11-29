// The Connect device against a fake dealer and a fake spclient: sign in, the token, the dealer, the
// device on the list, a phone's transfer and commands, and what goes wrong on the way.

#include "ClientId.h"
#include "ConnectDevice.h"
#include "FakeDealer.h"
#include "FakePlayer.h"
#include "ServerClock.h"
#include "check.h"
#include "fake/FakeClock.h"
#include "fake/FakeDatedHttp.h"
#include "fake/FakeRandom.h"

#include <functional>

using namespace App;

namespace {

const char* kDeviceId = "0123456789abcdef0123456789abcdef01234567";

// A console clock that runs behind the service's, for the rigs that put the server clock in front of the device.
struct Timing {
    int64_t consoleBehindMs { 0 };
    // Whether the device's clock follows the service's Date.
    bool apply { true };
};

struct Rig {
    FakeClock clock;
    FakeRandom random;
    FakeSpotify spotify { clock };
    ServerClock serverClock;
    FakeDatedHttp dated;
    TimedHttpClient timed;
    CorrectedClock corrected;
    FakeDealerConnector tls { clock };
    FakePlayer player { clock };
    std::vector<std::string> logs;
    int changes { 0 };
    int refusals { 0 };
    std::vector<std::string> transferFailures;
    std::unique_ptr<ConnectDevice> device;
    int nextId { 1 };

    explicit Rig(bool gzip = true, bool videoShape = false, bool videoTypes = false, const Timing* timing = nullptr)
        : dated(clock, timing ? timing->consoleBehindMs : 0, &spotify)
        , timed(dated, clock, serverClock, "test")
        , corrected(clock, serverClock, timing && timing->apply)
    {
        spotify.deviceId = kDeviceId;
        ConnectDevice::Options options;
        options.deviceName = "Nintendo Wii U";
        options.deviceId = kDeviceId;
        options.clientId = kKeymasterClientId;
        options.softwareVersion = "test";
        options.gzipPushes = gzip;
        options.videoShape = videoShape;
        options.videoTypes = videoTypes;
        ConnectDevice::Callbacks callbacks;
        callbacks.changed = [this] { ++changes; };
        callbacks.refused = [this] { ++refusals; };
        callbacks.transferFailed = [this](const char* reason) { transferFailures.push_back(reason); };
        callbacks.log = [this](const std::string& line) { logs.push_back(line); };
        serverClock.setLog([this](const std::string& line) { logs.push_back(line); });
        if (timing)
            device = std::make_unique<ConnectDevice>(ConnectDevice::Parts { timed, tls, corrected, random, player }, options, callbacks);
        else
            device = std::make_unique<ConnectDevice>(ConnectDevice::Parts { spotify, tls, clock, random, player }, options, callbacks);
    }

    void steps(int count, uint32_t waitMs = 20)
    {
        for (int i = 0; i < count; ++i)
            device->step(waitMs);
    }
    bool until(const std::function<bool()>& done, int maxSteps = 400)
    {
        for (int i = 0; i < maxSteps && !done(); ++i)
            device->step(20);
        return done();
    }
    bool ready()
    {
        device->start(spotify.userName, spotify.credential);
        return until([this] { return device->status() == ConnectDevice::Status::Ready; });
    }

    FakeDealerLink& link() { return tls.link(); }

    // Requests that pass the service's Date to the clock, a little apart.
    void sampleServerTime(int count = 30)
    {
        for (int i = 0; i < count; ++i) {
            clock.advance(37);
            device->spclient().request("GET", "/probe", "", "");
        }
    }
    size_t logged(const std::string& prefix) const
    {
        size_t found = 0;
        for (auto& line : logs)
            found += line.compare(0, prefix.size(), prefix) == 0;
        return found;
    }

    // A phone's command as the dealer sends it: gzip and base64 in payload.compressed, or the JSON
    // inline. Returns the key.
    std::string command(const std::string& commandJson, int messageId = 0, bool gzip = true, const std::string& sender = "phone-1")
    {
        if (!messageId)
            messageId = nextId++;
        std::string key = "key-" + std::to_string(messageId);
        std::string payload = "{\"message_id\":" + std::to_string(messageId) + ",\"sent_by_device_id\":\"" + sender + "\",\"command\":" + commandJson + "}";
        std::string frame = "{\"type\":\"request\",\"key\":\"" + key + "\",\"message_ident\":\"hm://connect-state/v1/player/command\",";
        if (gzip) {
            auto packed = gzipBytes(payload);
            frame += "\"headers\":{\"Transfer-Encoding\":\"gzip\"},\"payload\":{\"compressed\":\"" + base64Encode(packed.data(), packed.size()) + "\"}}";
        } else
            frame += "\"payload\":" + payload + "}";
        link().sendText(frame);
        steps(3);
        return key;
    }

    void message(const std::string& uri, const std::vector<uint8_t>& payload, bool gzip)
    {
        std::string frame = "{\"type\":\"message\",\"uri\":\"" + uri + "\",";
        if (gzip) {
            auto packed = gzipBytes(std::string(payload.begin(), payload.end()));
            frame += "\"headers\":{\"Transfer-Encoding\":\"gzip\"},\"payloads\":[\"" + base64Encode(packed.data(), packed.size()) + "\"]}";
        } else
            frame += "\"headers\":{},\"payloads\":[\"" + base64Encode(payload.data(), payload.size()) + "\"]}";
        link().sendText(frame);
        steps(3);
    }

    bool replied(const std::string& key, bool success) const
    {
        auto replies = tls.links.back()->replies();
        auto found = replies.find(key);
        return found != replies.end() && found->second == success;
    }

    const SeenPut& lastPut() const { return spotify.puts.back(); }
};

std::vector<uint8_t> transferState(const std::vector<std::string>& tracks, size_t current, int64_t positionMs, bool paused, uint64_t timestamp,
    const std::vector<std::string>& queue = { }, const std::string& outsideUri = "", const std::vector<std::pair<std::string, std::string>>& currentMetadata = { })
{
    auto track = [](const std::string& uri, const std::string& uid) {
        ProtoWriter out;
        out.string(1, uri);
        out.string(2, uid);
        return out;
    };
    auto currentTrack = [&](const std::string& uri, const std::string& uid) {
        ProtoWriter out = track(uri, uid);
        for (auto& pair : currentMetadata) {
            ProtoWriter entry;
            entry.string(1, pair.first);
            entry.string(2, pair.second);
            out.message(4, entry);
        }
        return out;
    };
    ProtoWriter playback;
    playback.varint(1, timestamp);
    playback.varint(2, static_cast<uint64_t>(positionMs));
    playback.varint(4, paused);
    playback.message(5, outsideUri.empty() ? currentTrack(tracks[current], "u" + std::to_string(current)) : currentTrack(outsideUri, "outside"));
    ProtoWriter page;
    for (size_t i = 0; i < tracks.size(); ++i)
        page.message(4, track(tracks[i], "u" + std::to_string(i)));
    ProtoWriter context;
    context.string(1, "spotify:playlist:0000000000000000000099");
    context.message(5, page);
    ProtoWriter session;
    session.message(2, context);
    session.string(3, outsideUri.empty() ? "u" + std::to_string(current) : std::string("outside"));
    ProtoWriter queueMessage;
    for (auto& uri : queue)
        queueMessage.message(1, track(uri, ""));
    ProtoWriter out;
    out.message(2, playback);
    out.message(3, session);
    if (!queue.empty())
        out.message(4, queueMessage);
    return out.data();
}

std::string transferCommand(const std::vector<uint8_t>& state)
{
    return "{\"endpoint\":\"transfer\",\"data\":\"" + base64Encode(state.data(), state.size()) + "\",\"options\":{\"restore_paused\":\"restore\"}}";
}

std::vector<std::string> tracks(int count)
{
    std::vector<std::string> out;
    for (int i = 1; i <= count; ++i)
        out.push_back(fakeTrackUri(i));
    return out;
}

bool near(int64_t value, int64_t want, int64_t slack = 1500)
{
    return value >= want - slack && value <= want + slack;
}

void signIn()
{
    Rig rig;
    check(rig.ready(), "the device signs in, connects to the dealer and goes on the list");
    check(rig.spotify.tokensIssued == 1 && rig.device->tokens().fresh(), "one login5 token, held in memory");
    check(rig.tls.hosts.size() == 1 && rig.tls.hosts[0] == "dealer.test:443", "the dealer from apresolve", rig.tls.hosts.empty() ? "" : rig.tls.hosts[0]);
    check(rig.link().requestLine.find("GET /?access_token=tok-1 ") == 0, "the upgrade carries the token");
    check(rig.spotify.puts.size() == 1 && rig.lastPut().reason == static_cast<uint32_t>(PutReason::NewDevice) && rig.lastPut().connectionId == "conn-1",
        "the first PUT says NEW_DEVICE with the connection id");
    check(rig.lastPut().disableVolume && rig.lastPut().volume == kFixedVolume && !rig.lastPut().active, "it says disable_volume, a fixed volume and not active");
    check(rig.device->devices().size() == 2, "the other devices come from the PUT's cluster");

    // A ping goes out every 30 s and the pong keeps the connection.
    rig.until([&] { return rig.link().pings >= 2; }, 5000);
    check(rig.link().pings >= 2 && rig.tls.links.size() == 1, "pings get pongs and the connection stays");

    rig.link().answerPings = false;
    rig.link().sendText("{\"type\":\"pong\"}");
    rig.clock.advance(45000);
    rig.device->step(20);
    check(rig.tls.links.size() == 1 && !rig.link().clientClosed, "a pong buffered during a stall counts before the deadline");
    rig.until([&] { return rig.tls.links.size() == 2; }, 4000);
    check(rig.tls.links.size() == 2, "no pong for 40 s drops the connection and connects again");
    rig.until([&] { return rig.spotify.puts.size() == 2; });
    check(rig.lastPut().reason == static_cast<uint32_t>(PutReason::NewDevice) && rig.lastPut().connectionId == "conn-2",
        "the new connection id registers again");

    Rig gzipOff(false);
    check(gzipOff.ready(), "with gzip pushes off it still signs in");
}

void transferAndCommands()
{
    Rig rig;
    rig.ready();
    auto list = tracks(4);
    uint64_t sent = rig.clock.unixMs() - 2000;
    auto key = rig.command(transferCommand(transferState(list, 1, 10000, false, sent)));
    check(rig.replied(key, true), "a transfer is answered with success");
    const PlayerState& state = rig.device->state();
    check(state.active && state.track.uri == list[1] && rig.player.uri() == list[1] && rig.player.playing(), "the transferred track plays here");
    check(near(rig.device->position(), 12000), "from where the phone was, plus the time since", std::to_string(rig.device->position()));
    rig.steps(20);
    check(rig.lastPut().active && rig.lastPut().trackUri == list[1] && rig.lastPut().lastCommandId == 1 && rig.lastPut().playing && !rig.lastPut().paused,
        "the PUT after it says active, playing, with the command's id");
    const TrackInfo* info = rig.device->trackInfo(list[1]);
    check(info && info->name == "Song 2" && info->artists == "Artist 2" && info->album == "Album 2" && info->durationMs == 202000
            && info->artUrl == "https://i.scdn.co/image/0202020202020202020202020202020202020202",
        "metadata from extended-metadata", info ? info->artUrl : "none");
    check(info && info->thumbUrl == "https://i.scdn.co/image/8282828282828282828282828282828282828282", "the thumb is the smallest cover, not the 640 one", info ? info->thumbUrl : "none");
    auto window = rig.device->window();
    check(window.size() == 4 && window[0].uri == list[0] && window[1].uri == list[1], "the window has one before, the current one and the rest");

    rig.command("{\"endpoint\":\"pause\"}");
    rig.steps(20);
    check(rig.device->state().paused && !rig.player.playing() && rig.lastPut().paused && rig.lastPut().playing, "pause, and the PUT says paused");
    int64_t at = rig.device->position();
    rig.steps(50);
    check(rig.device->position() == at, "paused, the position stays");
    rig.command("{\"endpoint\":\"resume\"}");
    check(!rig.device->state().paused && rig.player.playing(), "resume");
    rig.command("{\"endpoint\":\"seek_to\",\"value\":60000}");
    check(near(rig.device->position(), 60000, 500), "seek", std::to_string(rig.device->position()));
    rig.command("{\"endpoint\":\"skip_next\"}");
    check(rig.device->state().track.uri == list[2] && rig.player.uri() == list[2] && rig.device->position() < 1000, "next");
    rig.command("{\"endpoint\":\"skip_prev\"}");
    check(rig.device->state().track.uri == list[1], "previous near the start goes back a track");

    std::string queued = fakeTrackUri(7);
    auto addKey = rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + queued + "\"}}");
    check(rig.replied(addKey, true) && rig.device->state().nextTracks.size() >= 1 && rig.device->state().nextTracks[0].uri == queued,
        "a queued track goes first in the next tracks");
    rig.steps(20);
    check(rig.lastPut().nextTracks >= 3, "and the PUT lists the next tracks");
    rig.command("{\"endpoint\":\"skip_next\"}");
    check(rig.device->state().track.uri == queued, "next plays the queued track");
    rig.command("{\"endpoint\":\"skip_next\"}");
    check(rig.device->state().track.uri == list[2], "then the context goes on where it was");

    rig.command("{\"endpoint\":\"set_shuffling_context\",\"value\":true}");
    check(rig.device->state().shuffle && rig.device->state().track.uri == list[2], "shuffle on keeps the track");
    rig.command("{\"endpoint\":\"set_repeating_context\",\"value\":true}");
    rig.command("{\"endpoint\":\"set_repeating_track\",\"value\":true}");
    check(rig.device->state().repeatContext && rig.device->state().repeatTrack, "repeat context and track");
    rig.command("{\"endpoint\":\"set_repeating_track\",\"value\":false}");
    rig.command("{\"endpoint\":\"set_shuffling_context\",\"value\":false}");

    // The track ends by the clock and the next one starts.
    std::string before = rig.device->state().track.uri;
    rig.until([&] { return rig.device->state().track.uri != before; }, 20000);
    check(rig.device->state().track.uri == list[3], "a track that ends moves on to the next", rig.device->state().track.uri);

    // A command with the same sender and id again isn't applied again.
    int applied = rig.device->commandsApplied();
    auto again = rig.command("{\"endpoint\":\"skip_next\"}", 900);
    rig.command("{\"endpoint\":\"skip_next\"}", 900);
    check(rig.replied(again, true) && rig.device->commandsApplied() == applied + 1, "a replayed command is answered and applied once");

    auto unknown = rig.command("{\"endpoint\":\"no_such_thing\"}", 901);
    check(rig.replied(unknown, false), "an endpoint it doesn't know gets success false");
    rig.command("{\"endpoint\":\"no_such_thing\"}", 901);
    check(rig.replied(unknown, false), "a refused command sent again with the same id is refused again, not answered with success");
    auto inlineKey = rig.command("{\"endpoint\":\"pause\"}", 0, false);
    check(rig.replied(inlineKey, true) && rig.device->state().paused, "a request with its payload inline works too");

    for (auto& line : rig.logs) {
        if (line.find("tok-") != std::string::npos || line.find("s3cr3t") != std::string::npos || line.find("fakeuser") != std::string::npos
            || line.find("phone-1") != std::string::npos || line.find(kDeviceId) != std::string::npos) {
            check(false, "nothing secret or from the account in the log", line);
            return;
        }
    }
    check(true, "nothing secret or from the account in the log");
}

// The page starts a podcast the way a phone does: the show as the context, the episode as skip_to.
void showCommands()
{
    Rig rig;
    rig.ready();
    const std::string show = "spotify:show:0000000000000000000071";
    const std::string episode = "spotify:episode:0000000000000000000072";
    rig.spotify.commandAnswer = 200;
    check(rig.device->playFromPage(show, episode), "play an episode from the page");
    JsonValue sent;
    check(!rig.spotify.ownCommands.empty() && parseJson(rig.spotify.ownCommands.back(), sent)
            && sent["command"]["endpoint"].string() == "play" && sent["command"]["context"]["uri"].string() == show
            && sent["command"]["context"]["url"].string() == "context://" + show
            && sent["command"]["options"]["skip_to"]["track_uri"].string() == episode,
        "the command is the show as context with the episode in skip_to");
    check(rig.device->playFromPage(show, "") && parseJson(rig.spotify.ownCommands.back(), sent)
            && sent["command"]["context"]["uri"].string() == show && !sent["command"]["options"].has("skip_to"),
        "a show with no episode asked for has no skip_to");
}

// The page's play and queue: sent to this device through connect-state, applied here when that
// refuses or the command doesn't come back over the dealer.
void pageCommands()
{
    Rig rig;
    rig.ready();
    auto list = tracks(4);
    const std::string album = "spotify:album:0000000000000000000051";
    std::string context = "{\"uri\":\"" + album + "\",\"pages\":[{\"tracks\":[";
    for (size_t i = 0; i < list.size(); ++i)
        context += std::string(i ? "," : "") + "{\"uri\":\"" + list[i] + "\"}";
    context += "]}]}";
    rig.spotify.contexts["/context-resolve/v1/" + album] = context;

    check(!rig.device->queueFromPage(list[0]), "add to queue with nothing playing is refused");
    rig.spotify.commandAnswer = 404;
    check(rig.device->playFromPage(album, list[2]), "play from the page");
    check(rig.device->ownCommandsAppliedHere() == 1 && rig.device->state().track.uri == list[2] && rig.device->state().contextUri == album,
        "connect-state refusing it plays it here, from the track asked for");
    check(rig.spotify.count("/connect-state/v1/player/command/from/" + rig.spotify.deviceId + "/to/" + rig.spotify.deviceId) == 1,
        "the command goes to this device through connect-state");
    JsonValue sent;
    check(!rig.spotify.ownCommands.empty() && parseJson(rig.spotify.ownCommands.back(), sent)
            && sent["command"]["endpoint"].string() == "play" && sent["command"]["context"]["uri"].string() == album
            && sent["command"]["options"]["skip_to"]["track_uri"].string() == list[2],
        "the command is a phone's play: context and skip_to");

    rig.spotify.commandAnswer = 200;
    check(rig.device->playFromPage(album, ""), "play from the page again, from the top");
    rig.steps(2);
    check(rig.device->ownCommandsAppliedHere() == 1, "while connect-state has it, nothing is applied here yet");
    auto relayed = rig.command(rig.spotify.ownCommands.back().substr(11, rig.spotify.ownCommands.back().size() - 12), 700, true, rig.spotify.deviceId);
    check(rig.replied(relayed, true) && rig.device->state().track.uri == list[0], "the relayed play starts the context from the top");
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->ownCommandsAppliedHere() == 1, "a command that came back isn't applied twice");

    check(rig.device->queueFromPage(list[3]), "add to queue from the page");
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->ownCommandsAppliedHere() == 2 && !rig.device->state().nextTracks.empty() && rig.device->state().nextTracks[0].uri == list[3]
            && rig.device->state().nextTracks[0].provider == "queue",
        "a queue command that doesn't come back in time is applied here");
    auto late = rig.command(rig.spotify.ownCommands.back().substr(11, rig.spotify.ownCommands.back().size() - 12), 701, true, rig.spotify.deviceId);
    size_t queued = 0;
    for (auto& next : rig.device->state().nextTracks)
        queued += next.uri == list[3] && next.provider == "queue";
    check(rig.replied(late, true) && queued == 1, "its relay coming late doesn't queue the track again", std::to_string(queued));

    // Two queue commands close together: the first is applied here when the second goes out, and
    // each relay is told apart by its track, not by the endpoint they share.
    auto countQueued = [&](const std::string& uri) {
        size_t found = 0;
        for (auto& next : rig.device->state().nextTracks)
            found += next.uri == uri && next.provider == "queue";
        return found;
    };
    int appliedHere = rig.device->ownCommandsAppliedHere();
    const std::string first = fakeTrackUri(31);
    const std::string second = fakeTrackUri(32);
    check(rig.device->queueFromPage(first) && rig.device->queueFromPage(second), "two tracks queued from the page close together");
    std::string firstJson = rig.spotify.ownCommands[rig.spotify.ownCommands.size() - 2];
    std::string secondJson = rig.spotify.ownCommands.back();
    check(rig.device->ownCommandsAppliedHere() == appliedHere + 1 && countQueued(first) == 1, "the first is applied here when the second goes out");
    rig.command(firstJson.substr(11, firstJson.size() - 12), 702, true, rig.spotify.deviceId);
    check(countQueued(first) == 1 && countQueued(second) == 0, "the first one's relay isn't applied again or taken for the second's",
        std::to_string(countQueued(first)) + " " + std::to_string(countQueued(second)));
    rig.command(secondJson.substr(11, secondJson.size() - 12), 703, true, rig.spotify.deviceId);
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(countQueued(second) == 1 && rig.device->ownCommandsAppliedHere() == appliedHere + 1, "the second one's relay queues it once and nothing more is applied here",
        std::to_string(countQueued(second)));

    // A phone's queue command with the same endpoint doesn't stand in for the page's waiting one.
    const std::string phones = fakeTrackUri(33);
    const std::string pages = fakeTrackUri(34);
    check(rig.device->queueFromPage(pages), "a track queued from the page");
    rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + phones + "\"}}");
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(countQueued(phones) == 1 && countQueued(pages) == 1, "the phone's is applied and the page's is still applied here when its relay doesn't come");
    std::string pageJson = rig.spotify.ownCommands.back();
    rig.command(pageJson.substr(11, pageJson.size() - 12), 704, true, rig.spotify.deviceId);
    check(countQueued(pages) == 1, "and its late relay isn't applied again", std::to_string(countQueued(pages)));

    // A command still waiting for its relay goes with the sign-in it was sent under.
    check(rig.device->queueFromPage(list[2]), "add to queue from the page before a sign-out");
    int appliedBefore = rig.device->ownCommandsAppliedHere();
    rig.device->stop();
    rig.device->start(rig.spotify.userName, rig.spotify.credential);
    rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; });
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->ownCommandsAppliedHere() == appliedBefore, "a command from before the stop isn't applied after the next start");

    const std::string artist = "spotify:artist:0000000000000000000061";
    check(rig.device->like(album, true) && rig.device->like(artist, true) && rig.spotify.liked.count(album) && rig.spotify.liked.count(artist),
        "albums and artists can be liked");
    auto likedNow = rig.device->likedUris();
    check(std::find(likedNow.begin(), likedNow.end(), artist) != likedNow.end(), "likedUris carries what the page liked");
    check(!rig.device->like("spotify:playlist:0000000000000000000061", true), "a playlist isn't liked through the collection");
    for (auto& line : rig.logs) {
        if (line.find(rig.spotify.deviceId) != std::string::npos || line.find(album) != std::string::npos) {
            check(false, "the page's commands log no ids", line);
            return;
        }
    }
    check(true, "the page's commands log no ids");
}

void playAndContexts()
{
    Rig rig;
    rig.ready();
    auto list = tracks(5);
    std::string page = "{\"tracks\":[";
    for (size_t i = 0; i < 3; ++i)
        page += std::string(i ? "," : "") + "{\"uri\":\"" + list[i] + "\",\"uid\":\"p" + std::to_string(i) + "\"}";
    page += "]}";
    auto key = rig.command("{\"endpoint\":\"play\",\"context\":{\"uri\":\"spotify:album:0000000000000000000042\",\"pages\":[" + page
        + "]},\"options\":{\"skip_to\":{\"track_index\":2},\"seek_to\":5000,\"initially_paused\":false},\"play_origin\":{\"feature_identifier\":\"album\"}}");
    check(rig.replied(key, true) && rig.device->state().track.uri == list[2] && near(rig.device->position(), 5000, 500), "play with a context, skip_to and seek_to");

    // A context with no tracks is looked up with context-resolve, a page at a time.
    std::string first = "{\"uri\":\"spotify:playlist:0000000000000000000077\",\"pages\":[{\"tracks\":[{\"uri\":\"" + list[0] + "\"},{\"uri\":\"" + list[1]
        + "\"}],\"next_page_url\":\"hm://context-resolve/v1/page2\"}]}";
    rig.spotify.contexts["/context-resolve/v1/spotify:playlist:0000000000000000000077"] = first;
    rig.spotify.contexts["/context-resolve/v1/page2"] = "{\"tracks\":[{\"uri\":\"" + list[3] + "\"},{\"uri\":\"" + list[4] + "\"}]}";
    key = rig.command("{\"endpoint\":\"play\",\"context\":{\"uri\":\"spotify:playlist:0000000000000000000077\"},\"options\":{\"initially_paused\":true}}");
    check(rig.replied(key, true) && rig.device->state().track.uri == list[0] && rig.device->state().paused, "play resolves an empty context, paused");
    rig.command("{\"endpoint\":\"skip_next\"}");
    rig.steps(5);
    check(rig.device->state().nextTracks.size() == 2 && rig.device->state().nextTracks[1].uri == list[4], "the next page comes when the list runs low");

    check(rig.device->like(list[1], true) && rig.spotify.liked.count(list[1]) && rig.device->liked(list[1]), "like goes to the collection");
    check(rig.device->like(list[1], false) && !rig.spotify.liked.count(list[1]) && !rig.device->liked(list[1]), "and unlike");
    rig.spotify.liked.insert(list[4]);
    Rig other;
    other.spotify.liked = rig.spotify.liked;
    other.ready();
    other.command(transferCommand(transferState(list, 3, 0, false, other.clock.unixMs())));
    other.steps(5);
    check(other.device->liked(list[4]) && !other.device->liked(list[3]), "liked songs in the window are looked up");

    // The page's own commands.
    check(rig.device->play() && !rig.device->state().paused, "the page's play");
    check(rig.device->seek(30000) && near(rig.device->position(), 30000, 200), "the page's seek");
    check(rig.device->setRepeat("track") && rig.device->state().repeatTrack && !rig.device->setRepeat("all"), "the page's repeat");
    check(rig.device->pause() && rig.device->state().paused, "the page's pause");
}

void volumeIgnored()
{
    Rig rig;
    rig.ready();
    rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
    rig.steps(20);
    size_t puts = rig.spotify.puts.size();
    int applied = rig.device->commandsApplied();
    ProtoWriter volume;
    volume.varint(1, 1000);
    rig.message("hm://connect-state/v1/connect/volume", volume.data(), true);
    rig.steps(20);
    check(rig.spotify.puts.size() == puts && rig.device->commandsApplied() == applied, "a volume command changes nothing and sends no PUT");
    bool fixed = true;
    for (auto& put : rig.spotify.puts)
        fixed = fixed && put.volume == kFixedVolume && put.disableVolume;
    check(fixed, "every PUT has the fixed volume and disable_volume");
    auto key = rig.command("{\"endpoint\":\"set_volume\",\"value\":1000}");
    check(rig.replied(key, false), "a volume request is refused");
}

void echoes()
{
    Rig rig;
    rig.ready();
    rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
    rig.steps(20);
    size_t puts = rig.spotify.puts.size();
    // Every PUT comes back as a cluster update naming this device.
    ClusterUpdate update;
    ProtoWriter echo;
    echo.message(1, ProtoWriter());
    auto mine = encodeFakeCluster(kDeviceId, rig.clock.unixMs(), rig.spotify.allDevices());
    ProtoWriter wrapped;
    wrapped.bytes(1, mine);
    wrapped.varint(2, 2);
    rig.message("hm://connect-state/v1/cluster", wrapped.data(), true);
    rig.message("hm://connect-state/v1/cluster", wrapped.data(), false);
    check(rig.device->state().active && rig.spotify.puts.size() == puts, "an echo of its own state changes nothing and sends nothing");

    auto stale = encodeFakeCluster("phone-1", rig.clock.unixMs() - 60000, rig.spotify.allDevices());
    ProtoWriter staleUpdate;
    staleUpdate.bytes(1, stale);
    rig.message("hm://connect-state/v1/cluster", staleUpdate.data(), true);
    check(rig.device->state().active, "a cluster from before this device's turn is ignored");

    rig.spotify.activeId = "phone-1";
    auto takeover = encodeFakeCluster("phone-1", rig.clock.unixMs() + 1000, rig.spotify.allDevices());
    ProtoWriter takeoverUpdate;
    takeoverUpdate.bytes(1, takeover);
    rig.message("hm://connect-state/v1/cluster", takeoverUpdate.data(), true);
    rig.steps(5);
    check(!rig.device->state().active && !rig.player.playing() && rig.lastPut().reason == static_cast<uint32_t>(PutReason::BecameInactive),
        "another device taking over stops this one with BECAME_INACTIVE");
    check(rig.device->activeDeviceId() == "phone-1" && rig.device->devices().size() == 2, "and the device list says who plays");
    auto key = rig.command("{\"endpoint\":\"pause\"}");
    check(rig.replied(key, false), "a pause with nothing playing is refused");
}

void failures_()
{
    {
        // Messages nothing handles are logged by kind, never with the rest of the uri.
        Rig rig;
        rig.ready();
        rig.link().sendText("{\"type\":\"message\",\"uri\":\"hm://collection/collection/someone/json\",\"payloads\":[\"AAAA\"]}");
        rig.link().sendText("{\"type\":\"message\",\"uri\":\"hm://collection/collection/someone/json\",\"payloads\":[\"AAAA\"]}");
        rig.link().sendText("{\"type\":\"message\",\"uri\":\"hm://made-up/v9/thing/x?y=1\"}");
        rig.steps(5);
        auto logged = [&](const char* part) {
            return std::any_of(rig.logs.begin(), rig.logs.end(), [&](const std::string& line) { return line.find(part) != std::string::npos; });
        };
        check(logged("isn't for a player, ignored: hm://collection/collection, 3 bytes, 1 so far") && !logged("2 so far")
                && logged("a message nothing listens to: hm://made-up/v9, 0 bytes") && !logged("someone"),
            "unhandled messages are logged by kind and size, the first of each");
    }
    {
        Rig rig;
        rig.ready();
        size_t links = rig.tls.links.size();
        rig.link().sendText("{not json");
        rig.link().sendText("{\"type\":\"request\",\"key\":\"bad-1\",\"message_ident\":\"hm://connect-state/v1/player/command\",\"payload\":{\"compressed\":\"!!!\"}}");
        rig.link().sendText("{\"type\":\"message\",\"uri\":\"hm://connect-state/v1/cluster\",\"payloads\":[\"AAAA\"]}");
        rig.steps(5);
        check(rig.tls.links.size() == links && rig.device->status() == ConnectDevice::Status::Ready, "bad messages are dropped and the connection stays");
        check(rig.replied("bad-1", false), "a request whose payload doesn't decode gets success false");
        std::string big(kMaxWebSocketMessage + 1, 'x');
        rig.link().send(serverFrame(WsOpcode::Text, big));
        rig.until([&] { return rig.tls.links.size() == links + 1 && rig.device->status() == ConnectDevice::Status::Ready; }, 2000);
        check(rig.tls.links.size() == links + 1 && rig.device->status() == ConnectDevice::Status::Ready, "an oversize message drops the connection and it comes back");
    }
    {
        Rig rig;
        rig.ready();
        rig.link().closed = true;
        rig.until([&] { return rig.spotify.puts.size() == 2; }, 2000);
        check(rig.tls.links.size() == 2 && rig.lastPut().connectionId == "conn-2" && rig.device->status() == ConnectDevice::Status::Ready,
            "a dropped dealer connects again and registers its new connection id");
        rig.tls.refuseConnects = 2;
        rig.link().closed = true;
        uint64_t from = rig.clock.monotonicMs();
        rig.until([&] { return rig.tls.links.size() == 3; }, 4000);
        check(rig.tls.links.size() == 3 && rig.clock.monotonicMs() - from >= 3000, "failed connects back off before the next try");
        // Another connection id on the same socket registers again too.
        rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; });
        size_t puts = rig.spotify.puts.size();
        rig.link().sendText("{\"type\":\"message\",\"uri\":\"hm://pusher/v1/connections/conn-x\",\"headers\":{\"Spotify-Connection-Id\":\"conn-x\"}}");
        rig.until([&] { return rig.spotify.puts.size() > puts; });
        check(rig.lastPut().connectionId == "conn-x" && rig.lastPut().reason == static_cast<uint32_t>(PutReason::NewDevice), "a changed connection id registers again");
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
        rig.steps(20);
        rig.spotify.expireTokens();
        int issued = rig.spotify.tokensIssued;
        rig.command("{\"endpoint\":\"pause\"}");
        rig.steps(20);
        check(rig.spotify.tokensIssued == issued + 1 && rig.lastPut().paused, "an expired token gets a 401, a new token and the PUT again");
        rig.tls.nextUpgradeStatus = 401;
        rig.spotify.expireTokens();
        rig.link().closed = true;
        rig.until([&] { return rig.tls.links.size() == 3 && rig.device->status() == ConnectDevice::Status::Ready; }, 4000);
        check(rig.tls.links.size() == 3 && rig.link().requestLine.find("access_token=tok-" + std::to_string(rig.spotify.tokensIssued) + " ") != std::string::npos,
            "a 401 on the upgrade connects again with a new token");
    }
    {
        Rig rig;
        rig.spotify.tokenSeconds = 600;
        rig.ready();
        rig.until([&] { return rig.spotify.tokensIssued == 2; }, 20000);
        check(rig.spotify.tokensIssued == 2 && rig.clock.monotonicMs() < 600000, "a token is renewed before it runs out");
    }
    {
        Rig rig;
        rig.spotify.login = FakeSpotify::Login::Challenge;
        check(rig.ready() && rig.spotify.count("login5") == 2, "a hashcash challenge is solved");
    }
    {
        Rig rig;
        rig.spotify.login = FakeSpotify::Login::Refused;
        rig.device->start(rig.spotify.userName, rig.spotify.credential);
        rig.until([&] { return rig.device->status() == ConnectDevice::Status::Refused; });
        check(rig.device->status() == ConnectDevice::Status::Refused && rig.refusals == 1 && rig.tls.links.empty(), "a refused credential stops before the dealer");
    }
    {
        Rig rig;
        rig.spotify.login = FakeSpotify::Login::Busy;
        rig.device->start(rig.spotify.userName, rig.spotify.credential);
        rig.steps(50);
        check(rig.device->status() == ConnectDevice::Status::SigningIn && rig.refusals == 0, "login5 busy keeps trying");
        rig.spotify.login = FakeSpotify::Login::Ok;
        check(rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; }, 4000), "and gets there once it answers");
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
        rig.steps(20);
        rig.spotify.putAnswer = 429;
        rig.spotify.retryAfter = "2";
        size_t puts = rig.spotify.puts.size();
        rig.command("{\"endpoint\":\"pause\"}");
        rig.command("{\"endpoint\":\"resume\"}");
        rig.steps(20);
        check(rig.spotify.puts.size() == puts + 1, "a 429 holds the PUTs back");
        rig.spotify.putAnswer = 200;
        rig.until([&] { return rig.spotify.puts.size() == puts + 2; }, 400);
        check(rig.spotify.puts.size() == puts + 2 && !rig.lastPut().paused, "and the newest state goes after Retry-After");
        rig.device->stop();
        check(rig.lastPut().reason == static_cast<uint32_t>(PutReason::BecameInactive) && rig.link().clientClosed, "stop says goodbye and closes");
    }
}

} // namespace

void lookupsAndForget();

void playerProblems()
{
    {
        Rig rig;
        rig.ready();
        for (int i = 1; i <= 3; ++i)
            rig.player.refused.insert(fakeTrackUri(i));
        rig.command(transferCommand(transferState(tracks(6), 0, 0, false, rig.clock.unixMs())));
        rig.until([&] { return rig.player.uri() == fakeTrackUri(4); });
        check(rig.player.uri() == fakeTrackUri(4) && rig.device->state().index == 3, "three tracks that can't play are skipped");
        check(rig.device->notice() == "This track can't be played here" && rig.device->skipsInRow() == 3, "with the notice while it skips");
        rig.until([&] { return rig.device->notice().empty(); }, 400);
        check(rig.device->notice().empty() && rig.device->skipsInRow() == 0, "the notice goes once a track plays");
    }
    {
        // A network failure pauses on the same track and play loads it again.
        Rig rig;
        rig.ready();
        rig.player.refused.insert(fakeTrackUri(2));
        rig.player.refusedKind = PlayerFailure::Kind::Network;
        rig.command(transferCommand(transferState(tracks(6), 1, 0, false, rig.clock.unixMs())));
        rig.steps(40);
        check(rig.device->state().index == 1 && rig.device->state().paused && rig.player.loads() == 1,
            "a network failure pauses on the same track", std::to_string(rig.device->state().index) + " " + std::to_string(rig.player.loads()));
        check(rig.device->notice() == "Can't reach Spotify" && rig.device->skipsInRow() == 0, "with a Can't reach Spotify notice");
        rig.player.refused.clear();
        rig.device->play();
        rig.steps(5);
        check(rig.device->state().index == 1 && !rig.device->state().paused && rig.player.loads() == 2 && rig.device->notice().empty(),
            "play loads the same track again and the notice goes");
    }
    {
        Rig rig;
        rig.ready();
        rig.player.down = true;
        rig.command(transferCommand(transferState(tracks(6), 0, 0, false, rig.clock.unixMs())));
        rig.steps(40);
        check(rig.device->state().paused && rig.player.loads() == 1 && rig.device->notice() == "The audio player didn't start",
            "a player that didn't start pauses with a notice instead of skipping");
    }
    {
        // A sink that won't open pauses on the track with a notice, and play loads it again.
        Rig rig;
        rig.ready();
        rig.player.silent = true;
        rig.command(transferCommand(transferState(tracks(6), 0, 0, false, rig.clock.unixMs())));
        rig.steps(40);
        check(rig.device->state().index == 0 && rig.device->state().paused && rig.player.loads() == 1
                && rig.device->notice() == "The sound output didn't open",
            "a sink that won't open pauses with a notice instead of skipping", rig.device->notice());
        rig.player.silent = false;
        rig.device->play();
        rig.steps(5);
        check(!rig.device->state().paused && rig.player.loads() == 2 && rig.device->notice().empty(), "and play loads it again");
    }
    {
        Rig rig;
        rig.ready();
        for (int i = 1; i <= 15; ++i)
            rig.player.refused.insert(fakeTrackUri(i));
        rig.command(transferCommand(transferState(tracks(15), 0, 0, false, rig.clock.unixMs())));
        rig.steps(200);
        check(rig.device->state().paused && rig.player.loads() == kMaxSkipsInRow,
            "ten in a row that can't play stop the skipping and pause", std::to_string(rig.player.loads()) + " loads");
        check(rig.device->notice() == "None of these tracks can be played here", "with a notice that says so");
        rig.player.refused.erase(fakeTrackUri(kMaxSkipsInRow + 1));
        rig.device->play();
        rig.steps(5);
        check(rig.player.loads() == kMaxSkipsInRow + 1 && !rig.device->state().paused && rig.player.playing(),
            "play skips on to the next one that can play", std::to_string(rig.player.loads()) + " loads");
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
        rig.steps(10);
        int64_t duration = rig.device->state().durationMs;
        rig.player.seek(duration - kPreloadAheadMs - 1000);
        rig.steps(5);
        check(rig.player.preloads.empty(), "nothing preloads early", std::to_string(duration));
        rig.player.seek(duration - kPreloadAheadMs + 1000);
        rig.steps(5);
        check(rig.player.preloads.size() == 1 && rig.player.preloads[0] == fakeTrackUri(2), "the next track preloads 30 s before the end");
        rig.device->setRepeat("track");
        rig.device->next();
        rig.steps(2);
        rig.player.seek(rig.device->state().durationMs - 1000);
        rig.steps(5);
        check(rig.player.preloads.size() == 2 && rig.player.preloads[1] == rig.device->state().track.uri, "repeat track preloads itself");
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
        rig.steps(5);
        rig.player.homeEvent = -1;
        rig.steps(2);
        check(rig.device->state().paused && !rig.player.playing(), "HOME taking the audio pauses");
        rig.player.homeEvent = 1;
        rig.steps(2);
        check(!rig.device->state().paused && rig.player.playing(), "and it plays again once the audio is back");
        rig.device->pause();
        rig.player.homeEvent = -1;
        rig.steps(2);
        rig.player.homeEvent = 1;
        rig.steps(2);
        check(rig.device->state().paused, "a track paused before HOME stays paused");
    }
}

void lookupsAndForget()
{
    auto list = tracks(6);
    {
        // A failed page keeps its url and is asked again.
        Rig rig;
        rig.ready();
        rig.spotify.contexts["/context-resolve/v1/spotify:playlist:0000000000000000000077"] = "{\"uri\":\"spotify:playlist:0000000000000000000077\",\"pages\":[{\"tracks\":[{\"uri\":\""
            + list[0] + "\"},{\"uri\":\"" + list[1] + "\"}],\"next_page_url\":\"hm://context-resolve/v1/page2\"}]}";
        rig.command("{\"endpoint\":\"play\",\"context\":{\"uri\":\"spotify:playlist:0000000000000000000077\"},\"options\":{\"initially_paused\":true}}");
        rig.steps(300);
        check(rig.device->state().nextTracks.size() == 1, "a page that doesn't load adds nothing");
        rig.spotify.contexts["/context-resolve/v1/page2"] = "{\"tracks\":[{\"uri\":\"" + list[3] + "\"},{\"uri\":\"" + list[4] + "\"}]}";
        rig.steps(400);
        check(rig.device->state().nextTracks.size() == 3 && rig.device->state().nextTracks[2].uri == list[4], "and it is asked again later", std::to_string(rig.device->state().nextTracks.size()));
    }
    {
        // Failed metadata and liked lookups are asked again.
        Rig rig;
        rig.ready();
        rig.spotify.metadataStatus = 500;
        rig.spotify.containsStatus = 500;
        rig.command(transferCommand(transferState(list, 0, 0, true, rig.clock.unixMs())));
        rig.steps(100);
        check(!rig.device->trackInfo(list[0]), "no metadata while the service fails");
        rig.spotify.metadataStatus = 200;
        rig.spotify.containsStatus = 200;
        rig.steps(500);
        check(rig.device->trackInfo(list[0]) && rig.device->trackInfo(list[1]), "metadata arrives once it answers again");
    }
    {
        // The phone likes the playing song after its lookup said no: the collection's push asks again.
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(list, 0, 0, true, rig.clock.unixMs())));
        rig.steps(50);
        check(!rig.device->liked(list[0]), "the playing song isn't liked yet");
        rig.spotify.liked.insert(list[0]);
        rig.steps(50);
        check(!rig.device->liked(list[0]), "a settled lookup isn't asked again on its own");
        rig.message("hm://collection/collection/someone/json", { '{', '}' }, true);
        rig.steps(20);
        check(rig.device->liked(list[0]), "a collection push asks the playing song's heart again");
        rig.spotify.liked.erase(list[0]);
        rig.message("hm://collection/collection/someone/json", { '{', '}' }, true);
        rig.steps(20);
        check(!rig.device->liked(list[0]), "and an unlike on the phone takes it away");
    }
    {
        // Forget clears what belonged to the last account.
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(list, 0, 0, true, rig.clock.unixMs())), 9);
        rig.steps(20);
        rig.device->like(list[1], true);
        check(rig.device->liked(list[1]) && rig.device->state().active, "an account likes a track");
        rig.device->stop();
        check(!rig.device->liked(list[1]) && rig.device->likedUris().empty(), "stop forgets the hearts");
        rig.ready();
        rig.command(transferCommand(transferState(list, 0, 0, true, rig.clock.unixMs())), 9);
        rig.steps(5);
        check(rig.device->state().active, "and a command with the same id from the same phone is not taken as a replay");
    }
    {
        // A 4xx that isn't a 429 on the first PUT is told to the page.
        Rig rig;
        rig.spotify.putAnswer = 403;
        rig.device->start(rig.spotify.userName, rig.spotify.credential);
        rig.steps(1200);
        check(rig.device->notice().find("403") != std::string::npos && rig.device->status() != ConnectDevice::Status::Ready,
            "repeated refusals of the NewDevice PUT show the status", rig.device->notice());
        rig.spotify.putAnswer = 200;
        rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; }, 1500);
        check(rig.device->status() == ConnectDevice::Status::Ready && rig.device->notice().empty(), "and it clears once the device registers");
    }
}

void sleepTransferAndQueue()
{
    Rig rig;
    rig.ready();
    auto list = tracks(4);
    const std::string album = "spotify:album:0000000000000000000052";
    std::string context = "{\"uri\":\"" + album + "\",\"pages\":[{\"tracks\":[";
    for (size_t i = 0; i < list.size(); ++i)
        context += std::string(i ? "," : "") + "{\"uri\":\"" + list[i] + "\",\"uid\":\"u" + std::to_string(i) + "\"}";
    context += "]}]}";
    rig.spotify.contexts["/context-resolve/v1/" + album] = context;
    check(!rig.device->setSleepTimer(15), "a sleep timer with nothing playing is refused");
    rig.spotify.commandAnswer = 404;
    check(rig.device->playFromPage(album, list[0]) && rig.device->state().active, "playing from the page");

    // The phone's set_sleep_timer, in go-librespot's shape.
    auto timer = rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"duration\",\"duration_s\":2}}");
    check(rig.replied(timer, true) && rig.device->sleepAt() > 0, "a duration sets the time it pauses");
    rig.steps(20);
    check(rig.lastPut().sleep == 2, "and the PUT carries sleep_timer's timestamp");
    rig.until([&] { return rig.device->state().paused; }, 5000);
    check(rig.device->state().paused && rig.device->sleepAt() == 0, "the timer runs out and pauses");
    rig.command("{\"endpoint\":\"resume\"}");
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"end_of_track\"}}");
    check(rig.device->sleepAt() == -1, "end_of_track");
    rig.steps(20);
    check(rig.lastPut().sleep == 3, "and the PUT says end of track");
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"clear\"}}");
    check(rig.device->sleepAt() == 0, "clear turns it off");
    auto odd = rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"sometime\"}}");
    check(rig.replied(odd, true) && rig.device->sleepAt() == 0, "a timer type it doesn't know is taken as off");
    check(rig.device->setSleepTimer(30) && rig.device->sleepAt() > 0 && rig.device->sleepMinutes() == 30, "the page's 30 minutes");
    check(!rig.device->setSleepTimer(181) && !rig.device->setSleepTimer(-2), "minutes out of range are refused");
    rig.device->setSleepTimer(0);

    // The page's queue edits go out as set_queue.
    std::string queued = fakeTrackUri(9);
    check(rig.device->queueFromPage(queued) && rig.device->state().nextTracks[0].uri == queued, "a queued track");
    std::string queuedUid = rig.device->state().nextTracks[0].uid;
    check(!queuedUid.empty() && rig.device->removeFromQueue(queuedUid) && rig.device->state().nextTracks[0].uri != queued,
        "remove takes the queued track out", "uid " + std::to_string(queuedUid.size()) + " chars");
    check(!rig.device->removeFromQueue("no-such-uid"), "a uid it doesn't have is refused");
    check(rig.device->playNextFromPage(queued) && rig.device->state().nextTracks[0].uri == queued, "play next puts it first");
    check(rig.device->clearQueue() && (rig.device->state().nextTracks.empty() || rig.device->state().nextTracks[0].uri != queued),
        "clear takes out what was queued");

    // Transfer: away needs a device the cluster named, here needs another device playing.
    check(!rig.device->transferTo(""), "moving playback here while it plays here is refused");
    check(!rig.device->transferTo("not-in-the-cluster"), "a device the cluster didn't name is refused");
    check(rig.spotify.count("/connect-state/v1/connect/transfer/") == 0 && rig.device->transfersAsked() == 0, "and neither asks connect-state");
}

// The page's Play here while another device plays. connect-state answers 410 when the transfer is
// already on its way over the dealer, and 200 when it is taking it. Either way the transfer comes
// over the dealer, and only a transfer that never comes is an error.
void pageTransfer()
{
    auto awayRig = [](Rig& rig) {
        rig.ready();
        rig.spotify.activeId = "phone-1";
        auto takeover = encodeFakeCluster("phone-1", rig.clock.unixMs() + 1000, rig.spotify.allDevices());
        ProtoWriter update;
        update.bytes(1, takeover);
        rig.message("hm://connect-state/v1/cluster", update.data(), true);
        rig.steps(3);
    };
    auto applied = [](const Rig& rig) { return rig.logged("connect: transfer applied"); };
    for (int answer : { 410, 200 }) {
        Rig rig;
        awayRig(rig);
        rig.spotify.transferAnswer = answer;
        check(rig.device->activeDeviceId() == "phone-1" && !rig.device->state().active, "transfer: another device plays");
        check(rig.device->transferTo(""), ("transfer: a " + std::to_string(answer) + " is taken").c_str());
        rig.steps(3);
        check(rig.transferFailures.empty(), "transfer: and nothing fails while it is on its way");
        rig.clock.advance(300);
        rig.command(transferCommand(transferState(tracks(3), 1, 5000, false, rig.clock.unixMs())));
        rig.steps(5);
        rig.clock.advance(kTransferArriveMs + 1000);
        rig.steps(5);
        check(rig.device->state().active && rig.player.playing() && applied(rig) == 1,
            ("transfer: " + std::to_string(answer) + " then the transfer arrives, one transfer plays here").c_str(), std::to_string(applied(rig)));
        check(rig.transferFailures.empty(), ("transfer: " + std::to_string(answer) + " then the transfer arrives, no error after the wait").c_str());
    }
    {
        Rig rig;
        awayRig(rig);
        rig.spotify.transferAnswer = 410;
        check(rig.device->transferTo(""), "transfer: a 410 with nothing coming is taken first");
        rig.clock.advance(kTransferArriveMs - 500);
        rig.steps(5);
        check(rig.transferFailures.empty(), "transfer: no error before the wait is over");
        rig.clock.advance(1000);
        rig.steps(5);
        check(rig.transferFailures.size() == 1 && rig.transferFailures[0] == "no-device", "transfer: the error comes once the wait is over");
        rig.clock.advance(kTransferArriveMs * 2);
        rig.steps(5);
        check(rig.transferFailures.size() == 1, "transfer: and only once");
    }
    {
        Rig rig;
        awayRig(rig);
        rig.spotify.transferAnswer = 500;
        check(!rig.device->transferTo(""), "transfer: any other answer fails at once");
        rig.clock.advance(kTransferArriveMs * 2);
        rig.steps(5);
        check(rig.transferFailures.empty(), "transfer: and waits for nothing");
    }
}

// The other devices' names on the list: kept when an update carries an id, a hash or nothing in
// place of one, replaced when the device is renamed, recalled when a device leaves and comes back.
void deviceNames()
{
    Rig rig;
    rig.ready();
    const std::string show1 = "3f9c1d7e-52aa-4b0e-9d41-6c7b8e2a10f4";
    const std::string show2 = "9a8b7c6d5e4f30211234567890abcdef12345678";
    std::string active = "phone-1";
    auto send = [&](const std::vector<FakeDevice>& devices) {
        auto cluster = encodeFakeCluster(active, rig.clock.unixMs() + 1000, devices);
        ProtoWriter update;
        update.bytes(1, cluster);
        rig.message("hm://connect-state/v1/cluster", update.data(), true);
        rig.steps(2);
    };
    auto nameOf = [&](const std::string& id) {
        for (auto& device : rig.device->devices())
            if (device.id == id)
                return device.name;
        return std::string("(absent)");
    };
    send({ { "phone-1", "iPhone", 3 }, { show1, "Kitchen Echo Show", 4 }, { show2, "Den Echo Show", 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Kitchen Echo Show" && nameOf(show2) == "Den Echo Show", "names: the names seen are shown");
    send({ { "phone-1", "iPhone", 3 }, { show1, show1, 4 }, { show2, "", 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Kitchen Echo Show" && nameOf(show2) == "Den Echo Show", "names: an update with the id or nothing keeps them",
        nameOf(show1) + " / " + nameOf(show2));
    send({ { "phone-1", "iPhone", 3 }, { show1, "Echo Show 8 " + show1, 4 }, { show2, show2.substr(0, 20), 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Kitchen Echo Show" && nameOf(show2) == "Den Echo Show", "names: an id inside the name or a cut of it is still an id",
        nameOf(show1) + " / " + nameOf(show2));
    send({ { "phone-1", "iPhone", 3 }, { show1, "Bedroom Echo Show", 4 }, { show2, show2, 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Bedroom Echo Show" && nameOf(show2) == "Den Echo Show", "names: a rename shows, the other keeps its name",
        nameOf(show1) + " / " + nameOf(show2));
    send({ { "phone-1", "iPhone", 3 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "(absent)" && rig.device->devices().size() == 1, "names: a device that left is off the list");
    send({ { "phone-1", "iPhone", 3 }, { show1, show1, 4 }, { show2, show2, 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Bedroom Echo Show" && nameOf(show2) == "Den Echo Show", "names: a device that comes back without a name has its last one",
        nameOf(show1) + " / " + nameOf(show2));
    send({ { "phone-1", "iPhone", 3 }, { show1, show1, 4 }, { "speaker-9", "speaker-9", 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf("speaker-9") == "Unknown device", "names: a device never seen with a name is Unknown device, not its id", nameOf("speaker-9"));
    for (auto& device : rig.device->devices())
        check(device.name != device.id, "names: no device shows its id");
    // A reconnect keeps what was seen; a different account does not.
    rig.device->stop();
    rig.device->start(rig.spotify.userName, rig.spotify.credential);
    rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; });
    send({ { "phone-1", "iPhone", 3 }, { show1, show1, 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Bedroom Echo Show", "names: they stay across a reconnect", nameOf(show1));
    rig.device->stop();
    rig.spotify.userName = "someone-else";
    rig.device->start(rig.spotify.userName, rig.spotify.credential);
    rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; });
    send({ { "phone-1", "iPhone", 3 }, { show1, show1, 4 }, { kDeviceId, "Nintendo Wii U", 9 } });
    check(nameOf(show1) == "Unknown device", "names: and go with another sign-in", nameOf(show1));

    // Updates that leave name and type out of device_info, or device_info out altogether.
    auto typeOf = [&](const std::string& id) {
        for (auto& device : rig.device->devices())
            if (device.id == id)
                return device.type;
        return 99u;
    };
    auto noName = [](const std::string& id, uint32_t type) {
        FakeDevice device { id, "", type };
        device.noName = true;
        return device;
    };
    auto bare = [](const std::string& id) {
        FakeDevice device { id, "", 0 };
        device.noInfo = true;
        return device;
    };
    FakeDevice phone { "phone-1", "iPhone", 3 };
    FakeDevice self { kDeviceId, "Nintendo Wii U", 9 };
    send({ phone, { show1, "Kitchen Echo Show", 4 }, { show2, "Den Echo Show", 5 }, self });
    FakeDevice typeless = noName(show2, 0);
    typeless.noType = true;
    send({ phone, noName(show1, 4), typeless, self });
    check(nameOf(show1) == "Kitchen Echo Show" && nameOf(show2) == "Den Echo Show" && typeOf(show2) == 5,
        "names: an update with no name or type keeps both", nameOf(show1) + " / " + nameOf(show2) + " / " + std::to_string(typeOf(show2)));
    send({ phone, bare(show1), bare(show2), self });
    check(nameOf(show1) == "Kitchen Echo Show" && typeOf(show1) == 4 && nameOf(show2) == "Den Echo Show" && typeOf(show2) == 5,
        "names: an entry with no device_info keeps name and type", nameOf(show1) + " / " + std::to_string(typeOf(show1)));
    send({ phone, { show1, "Unknown device", 4 }, self });
    check(nameOf(show1) == "Kitchen Echo Show", "names: a placeholder name is no name", nameOf(show1));
    // Disappear, come back bare, then a real rename with no type.
    send({ phone, self });
    send({ phone, bare(show1), self });
    check(nameOf(show1) == "Kitchen Echo Show" && typeOf(show1) == 4, "names: back after leaving, bare, keeps name and type");
    FakeDevice renamed { show1, "Office Echo Show", 0 };
    renamed.noType = true;
    send({ phone, renamed, self });
    check(nameOf(show1) == "Office Echo Show" && typeOf(show1) == 4, "names: a rename with no type shows the new name and keeps the type",
        nameOf(show1));
    // Takeover and return: this device active, then the phone again, both with bare entries.
    active = kDeviceId;
    send({ phone, bare(show1), bare(show2), self });
    active = "phone-1";
    send({ bare("phone-1"), bare(show1), bare(show2), self });
    check(nameOf("phone-1") == "iPhone" && nameOf(show1) == "Office Echo Show" && nameOf(show2) == "Den Echo Show",
        "names: they stay across a takeover and back", nameOf("phone-1") + " / " + nameOf(show1));
    // A second id in device_info: named under one, later listed under it as the key with nothing else.
    FakeDevice linked { "speaker-key", "Living Room", 4 };
    linked.infoId = "speaker-info";
    send({ phone, linked, self });
    send({ phone, bare("speaker-info"), self });
    check(nameOf("speaker-info") == "Living Room" && typeOf("speaker-info") == 4, "names: a device listed under the second id its entry carried",
        nameOf("speaker-info"));
    FakeDevice placeholder { "speaker-new", "speaker-new", 0 };
    placeholder.noType = true;
    send({ phone, placeholder, self });
    send({ phone, { "speaker-new", "", 4 }, self });
    check(nameOf("speaker-new") == "Unknown device", "names: an id or empty name is never kept as a name", nameOf("speaker-new"));
    // The cache keeps at most kMaxKnownDevices ids.
    for (size_t i = 0; i < kMaxKnownDevices + 8; ++i)
        send({ phone, { "many-" + std::to_string(i), "Speaker " + std::to_string(i), 4 }, self });
    send({ phone, bare("many-0"), bare("many-" + std::to_string(kMaxKnownDevices + 7)), self });
    check(nameOf("many-0") == "Unknown device" && nameOf("many-" + std::to_string(kMaxKnownDevices + 7)) == "Speaker " + std::to_string(kMaxKnownDevices + 7),
        "names: the oldest ids go once the cache is full");
    // A sign-out drops them even for the same account.
    rig.device->stop();
    rig.device->forgetDevices();
    rig.device->start(rig.spotify.userName, rig.spotify.credential);
    rig.until([&] { return rig.device->status() == ConnectDevice::Status::Ready; });
    send({ phone, bare(show2), self });
    check(nameOf(show2) == "Unknown device", "names: a sign-out forgets them", nameOf(show2));
    bool idInLog = false;
    for (auto& line : rig.logs)
        idInLog = idInLog || line.find(show1) != std::string::npos || line.find(show2) != std::string::npos;
    check(!idInLog, "names: the log never carries a device id");
}

// Another device active: the cluster it publishes lists a speaker this one saw named under another
// key with no name, tied to it only by device_info's deduplication id. Names kept that way, the
// fallbacks for a device never seen named, and the cache's text for the next start.
void deviceNamesElsewhere()
{
    const std::string show1 = "3f9c1d7e-52aa-4b0e-9d41-6c7b8e2a10f4";
    const std::string show1Elsewhere = "b7e14c02a9d35f6e8c1b0a7d4e2f9c3b51a6d8e0";
    const std::string show2 = "9a8b7c6d5e4f30211234567890abcdef12345678";
    const std::string show2Elsewhere = "e0c5a1f7b3d9426e8a0c1f5b7d3e9a2c4b6d8f01";
    std::string text;
    {
        Rig rig;
        rig.ready();
        std::string active = kDeviceId;
        auto send = [&](const std::vector<FakeDevice>& devices) {
            auto cluster = encodeFakeCluster(active, rig.clock.unixMs() + 1000, devices);
            ProtoWriter update;
            update.bytes(1, cluster);
            rig.message("hm://connect-state/v1/cluster", update.data(), true);
            rig.steps(2);
        };
        auto nameOf = [&](const std::string& id) {
            for (auto& device : rig.device->devices())
                if (device.id == id)
                    return device.name;
            return std::string("(absent)");
        };
        FakeDevice phone { "phone-1", "iPhone", 3 };
        FakeDevice self { kDeviceId, "Nintendo Wii U", 9 };
        FakeDevice named1 { show1, "Kitchen Echo Show", 4 };
        named1.dedupId = "echo-kitchen";
        FakeDevice named2 { show2, "Den Echo Show", 4 };
        named2.dedupId = "echo-den";
        send({ phone, named1, named2, self });
        check(nameOf(show1) == "Kitchen Echo Show" && nameOf(show2) == "Den Echo Show", "elsewhere: the names this device's turn lists");
        check(rig.device->takeKnownDevicesChanged() && !rig.device->takeKnownDevicesChanged(), "elsewhere: new names mark the cache changed once");
        active = "phone-1";
        FakeDevice other1 { show1Elsewhere, show1Elsewhere, 4 };
        other1.infoId = "-";
        other1.dedupId = "echo-kitchen";
        FakeDevice other2 { show2Elsewhere, "", 4 };
        other2.noName = true;
        other2.infoId = "-";
        other2.dedupId = "echo-den";
        send({ phone, other1, other2, self });
        check(nameOf(show1Elsewhere) == "Kitchen Echo Show" && nameOf(show2Elsewhere) == "Den Echo Show",
            "elsewhere: a speaker listed under another key keeps its name by its deduplication id", nameOf(show1Elsewhere) + " / " + nameOf(show2Elsewhere));
        check(rig.device->devices().size() == 3 && rig.device->devices()[0].id == "phone-1" && rig.device->devices()[1].id == show1Elsewhere,
            "elsewhere: in the cluster's order");
        rig.device->takeKnownDevicesChanged();
        active = kDeviceId;
        send({ phone, named1, named2, self });
        check(nameOf(show1) == "Kitchen Echo Show", "elsewhere: and back");
        check(!rig.device->takeKnownDevicesChanged(), "elsewhere: the same names don't mark the cache changed");
        // Never named anywhere: the model, then an alias's name, then Unknown device.
        active = "phone-1";
        FakeDevice modelOnly { "a1b2c3d4e5f60718293a4b5c6d7e8f9012345678", "", 4 };
        modelOnly.noName = true;
        modelOnly.brand = "Amazon";
        modelOnly.model = "Echo Show 5";
        FakeDevice branded { "f1e2d3c4b5a60718293a4b5c6d7e8f9012345678", "", 4 };
        branded.noName = true;
        branded.brand = "Amazon";
        branded.model = "Amazon Echo Dot";
        FakeDevice group { "0f1e2d3c4b5a60718293a4b5c6d7e8f901234567", "", 4 };
        group.noName = true;
        group.aliasName = "Everywhere";
        send({ phone, modelOnly, branded, group, self });
        check(nameOf(modelOnly.id) == "Amazon Echo Show 5" && nameOf(branded.id) == "Amazon Echo Dot" && nameOf(group.id) == "Everywhere",
            "elsewhere: a device never seen named shows its model or its alias", nameOf(modelOnly.id) + " / " + nameOf(branded.id) + " / " + nameOf(group.id));
        // A later real name wins over the model.
        FakeDevice realName = modelOnly;
        realName.noName = false;
        realName.name = "Kitchen Echo Show 5";
        send({ phone, realName, self });
        modelOnly.model.clear();
        modelOnly.brand.clear();
        send({ phone, modelOnly, self });
        check(nameOf(modelOnly.id) == "Kitchen Echo Show 5", "elsewhere: a real name seen later is kept over the model", nameOf(modelOnly.id));
        text = rig.device->knownDevicesText();
        bool idInLog = false;
        for (auto& line : rig.logs)
            idInLog = idInLog || line.find(show1Elsewhere) != std::string::npos || line.find("echo-kitchen") != std::string::npos;
        check(!idInLog, "elsewhere: the log never carries an id");
    }
    check(text.find("Kitchen Echo Show") != std::string::npos && text.find("fakeuser") == std::string::npos,
        "elsewhere: the cache's text holds the names and not the account's name", text.substr(0, 80));
    {
        // The next start: names before any cluster names them, for the same account only.
        Rig rig;
        rig.device->loadKnownDevices(rig.spotify.userName, text);
        check(!rig.device->takeKnownDevicesChanged(), "elsewhere: names read back don't mark the cache changed");
        rig.ready();
        rig.device->takeKnownDevicesChanged();
        FakeDevice phone { "phone-1", "iPhone", 3 };
        phone.noName = true;
        FakeDevice other1 { show1Elsewhere, "", 4 };
        other1.noName = true;
        other1.infoId = "-";
        FakeDevice other2 { show2Elsewhere, "", 4 };
        other2.noName = true;
        other2.infoId = "-";
        other2.dedupId = "echo-den";
        auto cluster = encodeFakeCluster("phone-1", rig.clock.unixMs() + 1000, { phone, other1, other2, { kDeviceId, "Nintendo Wii U", 9 } });
        ProtoWriter update;
        update.bytes(1, cluster);
        rig.message("hm://connect-state/v1/cluster", update.data(), true);
        rig.steps(2);
        auto devices = rig.device->devices();
        check(devices.size() == 3 && devices[1].name == "Kitchen Echo Show" && devices[2].name == "Den Echo Show",
            "elsewhere: a cold start has the names from the cache's text", devices.size() == 3 ? devices[1].name + " / " + devices[2].name : std::string("?"));
        check(!rig.device->takeKnownDevicesChanged(), "elsewhere: names the cache already has don't mark it changed");
    }
    {
        Rig rig;
        rig.device->loadKnownDevices("someone-else", text);
        rig.ready();
        FakeDevice other1 { show1, "", 4 };
        other1.noName = true;
        auto cluster = encodeFakeCluster("phone-1", rig.clock.unixMs() + 1000, { other1, { kDeviceId, "Nintendo Wii U", 9 } });
        ProtoWriter update;
        update.bytes(1, cluster);
        rig.message("hm://connect-state/v1/cluster", update.data(), true);
        rig.steps(2);
        check(rig.device->devices().size() == 1 && rig.device->devices()[0].name == "Unknown device", "elsewhere: another account's cache text is not used");
    }
    {
        Rig rig;
        rig.device->loadKnownDevices(rig.spotify.userName, text.substr(0, text.find('\n') + 1) + "=\n=4,\nid-only\nid-2=x,Bad\n" + std::string(5000, 'x') + "=4,Big\n");
        rig.ready();
        std::string kept = rig.device->knownDevicesText();
        check(kept.find("Big") == std::string::npos && kept.find("Bad") == std::string::npos && kept.find("id-only") == std::string::npos,
            "elsewhere: broken cache text is ignored line by line");
    }
}

// The page's command applied here and its relay coming after, with the phone's own commands in
// between: each takes effect once.
void relayRaces()
{
    Rig rig;
    rig.ready();
    auto list = tracks(6);
    rig.command(transferCommand(transferState(list, 0, 10000, false, rig.clock.unixMs() - 2000)));
    rig.spotify.commandAnswer = 200;
    auto relay = [&](int id) {
        std::string json = rig.spotify.ownCommands.back();
        return rig.command(json.substr(11, json.size() - 12), id, true, rig.spotify.deviceId);
    };
    // The page plays the third track from the queue; the relay is slow and comes after the fallback.
    const auto& next = rig.device->state().nextTracks;
    check(next.size() >= 2 && rig.device->playQueued(next[1].uid), "the page plays an entry from the queue");
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->state().track.uri == list[2], "it plays here once the relay is late", rig.device->state().track.uri);
    // The phone skips on its own before the page's relay lands.
    rig.command("{\"endpoint\":\"skip_next\"}");
    check(rig.device->state().track.uri == list[3], "the phone's skip moves on one", rig.device->state().track.uri);
    auto late = relay(801);
    check(rig.replied(late, true) && rig.device->state().track.uri == list[3], "the page's late relay doesn't skip again", rig.device->state().track.uri);
    // A sleep timer sent from the page, its relay rounded by the dealer, still matches.
    check(rig.device->setSleepTimer(15), "a sleep timer from the page");
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"duration\",\"duration_s\":899}}", 802, true, rig.spotify.deviceId);
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->ownCommandsAppliedHere() == 1, "its relay with another duration_s counts as come back", std::to_string(rig.device->ownCommandsAppliedHere()));

    // Two timers close together: the older relay goes with the older timer, so the newer one stays.
    check(rig.device->setSleepTimer(15) && rig.device->setSleepTimer(30), "two sleep timers from the page close together");
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"duration\",\"duration_s\":900}}", 803, true, rig.spotify.deviceId);
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"duration\",\"duration_s\":1800}}", 804, true, rig.spotify.deviceId);
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->sleepMinutes() == 30, "the newer timer is the one that holds", std::to_string(rig.device->sleepMinutes()));

    // Two queue edits close together: the second starts from the queue with the first in.
    std::vector<ContextTrack> before = rig.device->state().nextTracks;
    check(before.size() >= 2, "a queue to edit", std::to_string(before.size()));
    if (before.size() < 2)
        return;
    check(rig.device->removeFromQueue(before[0].uid) && rig.device->removeFromQueue(before[1].uid), "two entries taken out close together");
    std::string second = rig.spotify.ownCommands.back();
    check(second.find(before[0].uid) == std::string::npos && second.find(before[1].uid) == std::string::npos,
        "the second set_queue leaves out both entries");
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    bool gone = true;
    for (auto& track : rig.device->state().nextTracks)
        gone = gone && track.uid != before[0].uid && track.uid != before[1].uid;
    check(gone, "and neither comes back once both are applied");

    // A play that fails here when its relay is late doesn't stand in for that relay.
    const std::string album = "spotify:album:0000000000000000000099";
    auto songs = tracks(3);
    std::string context = "{\"uri\":\"" + album + "\",\"pages\":[{\"tracks\":[{\"uri\":\"" + songs[0] + "\"},{\"uri\":\"" + songs[1] + "\"}]}]}";
    check(rig.device->playFromPage(album, ""), "a play from the page for a context that can't be looked up yet");
    rig.clock.advance(kOwnCommandRelayMs + 100);
    rig.steps(2);
    check(rig.device->state().contextUri != album, "the play applied here fails");
    rig.spotify.contexts["/context-resolve/v1/" + album] = context;
    auto played = relay(805);
    check(rig.replied(played, true) && rig.device->state().contextUri == album, "its relay that comes after is applied, not taken as done",
        rig.device->state().contextUri);
}

// What a relay of the page's own command has to match, and what a phone command with other
// fields must not be taken for.
void ownCommandKeys()
{
    Rig rig;
    rig.ready();
    auto list = tracks(6);
    rig.command(transferCommand(transferState(list, 0, 10000, false, rig.clock.unixMs() - 2000)));
    rig.spotify.commandAnswer = 200;
    auto settle = [&] {
        rig.clock.advance(kOwnCommandRelayMs + 100);
        rig.steps(2);
    };
    auto body = [&] {
        std::string json = rig.spotify.ownCommands.back();
        return json.substr(11, json.size() - 12);
    };
    int here = rig.device->ownCommandsAppliedHere();

    // A sleep timer's relay a second over still matches.
    check(rig.device->setSleepTimer(15), "keys: a sleep timer from the page");
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"duration\",\"duration_s\":901}}", 901, true, rig.spotify.deviceId);
    check(rig.device->sleepMinutes() == 15, "keys: minutes right after the 901 relay", std::to_string(rig.device->sleepMinutes()));
    settle();
    check(rig.device->ownCommandsAppliedHere() == here, "keys: the 901 relay counts as come back", std::to_string(rig.device->ownCommandsAppliedHere()));

    // A phone timer after the page's timer was applied here isn't taken for its late relay.
    check(rig.device->setSleepTimer(15), "keys: another sleep timer from the page");
    settle();
    rig.command("{\"endpoint\":\"set_sleep_timer\",\"timer_type\":{\"type\":\"duration\",\"duration_s\":2700}}");
    check(rig.device->sleepMinutes() == 45, "keys: the phone's 45 minutes after it holds", std::to_string(rig.device->sleepMinutes()));
    here = rig.device->ownCommandsAppliedHere();

    // A queued song whose relay comes back with a uid is queued once.
    std::string song = fakeTrackUri(21);
    check(rig.device->queueFromPage(song), "keys: a song queued from the page");
    rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + song + "\",\"uid\":\"qrelay00000001\",\"provider\":\"queue\"}}", 902, true,
        rig.spotify.deviceId);
    settle();
    int copies = 0;
    for (auto& track : rig.device->state().nextTracks)
        copies += track.uri == song;
    check(copies == 1 && rig.device->ownCommandsAppliedHere() == here, "keys: its relay with a uid is the same song, queued once", std::to_string(copies));

    // A relay of the waiting endpoint that doesn't match says what each side had.
    std::string other = fakeTrackUri(22);
    check(rig.device->queueFromPage(fakeTrackUri(23)), "keys: another song queued from the page");
    rig.logs.clear();
    rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + other + "\"}}", 903, true, rig.spotify.deviceId);
    bool logged = false;
    for (auto& line : rig.logs)
        logged = logged || (line.find("doesn't match the page's waiting one") != std::string::npos && line.find(other) != std::string::npos);
    check(logged, "keys: a relay that doesn't match logs both keys");
    settle();

    // A phone set_queue with the same uris and other uids isn't taken for the page's late relay.
    std::vector<ContextTrack> before = rig.device->state().nextTracks;
    auto entry = std::find_if(before.begin(), before.end(), [](const ContextTrack& track) { return track.provider != "queue"; });
    check(entry != before.end() && rig.device->removeFromQueue(entry->uid), "keys: an entry taken out from the page");
    settle();
    std::string phone = body();
    for (auto& track : rig.device->state().nextTracks) {
        if (track.provider != "queue")
            continue;
        std::string from = "\"uid\":\"" + track.uid + "\"";
        size_t at = phone.find(from);
        if (at != std::string::npos)
            phone.replace(at, from.size(), "\"uid\":\"p" + track.uid + "\"");
    }
    rig.command(phone);
    bool renamed = false;
    for (auto& track : rig.device->state().nextTracks)
        renamed = renamed || (track.provider == "queue" && track.uid.compare(0, 2, "pq") == 0);
    check(renamed, "keys: the phone's set_queue with other uids is applied");

    // A phone play of another context, or another track of the same one, isn't taken for the
    // page's late play.
    const std::string album = "spotify:album:0000000000000000000061";
    const std::string second = "spotify:album:0000000000000000000062";
    auto songs = tracks(3);
    std::string pages = "\"pages\":[{\"tracks\":[{\"uri\":\"" + songs[0] + "\"},{\"uri\":\"" + songs[1] + "\"},{\"uri\":\"" + songs[2] + "\"}]}]";
    rig.spotify.contexts["/context-resolve/v1/" + album] = "{\"uri\":\"" + album + "\"," + pages + "}";
    rig.spotify.contexts["/context-resolve/v1/" + second] = "{\"uri\":\"" + second + "\"," + pages + "}";
    check(rig.device->playFromPage(album, songs[0]), "keys: a play from the page");
    settle();
    check(rig.device->state().contextUri == album, "keys: applied here when its relay is late", rig.device->state().contextUri);
    rig.command("{\"endpoint\":\"play\",\"context\":{\"uri\":\"" + second + "\"},\"options\":{\"skip_to\":{\"track_uri\":\"" + songs[0] + "\"}}}");
    check(rig.device->state().contextUri == second, "keys: the phone's play of another context is applied", rig.device->state().contextUri);
    check(rig.device->playFromPage(album, songs[0]), "keys: the page plays the album again");
    settle();
    rig.command("{\"endpoint\":\"play\",\"context\":{\"uri\":\"" + album + "\"},\"options\":{\"skip_to\":{\"track_uri\":\"" + songs[2] + "\"}}}");
    check(rig.device->state().track.uri == songs[2], "keys: the phone's play of another track is applied", rig.device->state().track.uri);
}

void queueOrder()
{
    // A queued song ends and the context goes on from the track that was playing, not from track 0.
    {
        Rig rig;
        rig.ready();
        auto list = tracks(4);
        uint64_t sent = rig.clock.unixMs() - 2000;
        rig.command(transferCommand(transferState(list, 0, 10000, false, sent)));
        check(rig.device->state().track.uri == list[0] && rig.device->state().index == 0, "a transfer at the first track plays it");
        std::string queued = fakeTrackUri(7);
        rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + queued + "\"}}");
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == queued, "next plays the queued track");
        check(!rig.device->state().nextTracks.empty() && rig.device->state().nextTracks[0].uri == list[1],
            "with the first track's successor listed next", rig.device->state().nextTracks.empty() ? "none" : rig.device->state().nextTracks[0].uri);
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[1] && rig.device->state().index == 1, "next after the queued track is track 1, not track 0",
            rig.device->state().track.uri);
    }
    {
        Rig rig;
        rig.ready();
        auto list = tracks(4);
        uint64_t sent = rig.clock.unixMs() - 2000;
        rig.command(transferCommand(transferState(list, 0, 10000, false, sent)));
        std::string queued = fakeTrackUri(7);
        rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + queued + "\"}}");
        rig.command("{\"endpoint\":\"skip_next\"}");
        rig.until([&] { return rig.device->state().track.uri != queued; }, 400000);
        check(rig.device->state().track.uri == list[1], "a queued track that ends hands over to track 1", rig.device->state().track.uri);
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[2], "and the context goes on from there", rig.device->state().track.uri);
    }
    {
        Rig rig;
        rig.ready();
        auto list = tracks(4);
        const std::string album = "spotify:album:0000000000000000000053";
        std::string context = "{\"uri\":\"" + album + "\",\"pages\":[{\"tracks\":[";
        for (size_t i = 0; i < list.size(); ++i)
            context += std::string(i ? "," : "") + "{\"uri\":\"" + list[i] + "\",\"uid\":\"u" + std::to_string(i) + "\"}";
        context += "]}]}";
        rig.spotify.contexts["/context-resolve/v1/" + album] = context;
        rig.spotify.commandAnswer = 404;
        check(rig.device->playFromPage(album, list[0]) && rig.device->state().track.uri == list[0], "playing from the page at the first track");
        check(rig.device->queueFromPage(fakeTrackUri(9)), "a song queued from the page");
        rig.command("{\"endpoint\":\"skip_next\"}");
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[1], "the page's queued song is followed by track 1", rig.device->state().track.uri);
    }
    {
        // A transfer whose current track isn't in the context plays it first, then the context from its start.
        Rig rig;
        rig.ready();
        auto list = tracks(4);
        uint64_t sent = rig.clock.unixMs() - 2000;
        std::string outside = fakeTrackUri(8);
        rig.command(transferCommand(transferState(list, 0, 10000, false, sent, { }, outside)));
        check(rig.device->state().track.uri == outside, "a track outside the context plays first");
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[0], "the context starts from track 0 after it", rig.device->state().track.uri);
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[1], "and goes on", rig.device->state().track.uri);
    }
    {
        Rig rig;
        rig.ready();
        auto list = tracks(4);
        uint64_t sent = rig.clock.unixMs() - 2000;
        std::string outside = fakeTrackUri(8);
        std::string queued = fakeTrackUri(7);
        rig.command(transferCommand(transferState(list, 0, 10000, false, sent, { queued }, outside)));
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == queued, "the transferred queue plays after an outside track");
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[0], "and then the context from track 0", rig.device->state().track.uri);
        rig.command("{\"endpoint\":\"add_to_queue\",\"track\":{\"uri\":\"" + queued + "\"}}");
        rig.command("{\"endpoint\":\"skip_next\"}");
        rig.command("{\"endpoint\":\"skip_next\"}");
        check(rig.device->state().track.uri == list[1], "a song queued from track 0 is followed by track 1 once the outside start is behind", rig.device->state().track.uri);
    }
    {
        // The only upcoming track of a two-track album taken out of the queue stays out.
        Rig rig;
        rig.ready();
        auto list = tracks(2);
        uint64_t sent = rig.clock.unixMs() - 2000;
        rig.command(transferCommand(transferState(list, 0, 10000, false, sent)));
        const auto& next = rig.device->state().nextTracks;
        check(next.size() == 1 && next[0].uri == list[1], "the second track is the only one next");
        rig.spotify.commandAnswer = 404;
        check(!next.empty() && rig.device->removeFromQueue(next[0].uid), "the page takes it out");
        check(rig.device->state().nextTracks.empty(), "nothing is next after the last context entry is taken out",
            rig.device->state().nextTracks.empty() ? "" : rig.device->state().nextTracks[0].uri);
    }
}

void loadLatency()
{
    {
        Rig rig;
        rig.ready();
        int asked = -1;
        rig.player.onLoad = [&] { asked = rig.spotify.count("/extended-metadata/"); };
        int before = rig.spotify.count("/extended-metadata/");
        rig.command(transferCommand(transferState(tracks(6), 0, 0, false, rig.clock.unixMs())));
        check(rig.player.loads() == 1 && asked == before, "the player loads before the window's metadata is asked for", std::to_string(asked) + " of " + std::to_string(before));
        check(rig.spotify.count("/extended-metadata/") > before, "and the window's metadata is asked for after");
        check(rig.device->state().durationMs > 0, "the duration arrives once it's known");
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 10000, false, rig.clock.unixMs() - 600000)));
        check(near(rig.device->position(), 70000), "a transfer's catch-up stops at 60 s", std::to_string(rig.device->position()));
    }
    {
        Rig rig;
        rig.ready();
        rig.clock.setUnixMs(5000000);
        rig.command(transferCommand(transferState(tracks(3), 0, 10000, false, 1000000)));
        check(near(rig.device->position(), 10000), "a clock before 2020 doesn't move a transfer on", std::to_string(rig.device->position()));
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs())));
        rig.steps(20);
        rig.clock.setUnixMs(5000000);
        rig.spotify.activeId = "phone-1";
        auto older = encodeFakeCluster("phone-1", 1000, rig.spotify.allDevices());
        ProtoWriter update;
        update.bytes(1, older);
        rig.message("hm://connect-state/v1/cluster", update.data(), true);
        check(!rig.device->state().active, "a clock before 2020 skips the compare, so another device's cluster is a takeover");
    }
    {
        Rig rig;
        rig.ready();
        auto list = tracks(5);
        std::string uri = "spotify:playlist:0000000000000000000055";
        auto context = [&](const std::vector<std::string>& uris) {
            std::string out = "{\"uri\":\"" + uri + "\",\"pages\":[{\"tracks\":[";
            for (size_t i = 0; i < uris.size(); ++i)
                out += std::string(i ? "," : "") + "{\"uri\":\"" + uris[i] + "\"}";
            return out + "]}]}";
        };
        rig.command("{\"endpoint\":\"play\",\"context\":" + context({ list[0], list[1], list[2] }) + "}");
        int loads = rig.player.loads();
        auto key = rig.command("{\"endpoint\":\"update_context\",\"context\":" + context({ list[0], list[3], list[4] }) + "}");
        check(rig.replied(key, true) && rig.device->state().nextTracks.size() >= 2 && rig.device->state().nextTracks[0].uri == list[3],
            "update_context puts the phone's edit into the next tracks");
        check(rig.player.loads() == loads && rig.device->state().track.uri == list[0], "and the playing track keeps playing");
        key = rig.command("{\"endpoint\":\"update_context\",\"context\":" + context({ list[1], list[2] }) + "}");
        check(rig.replied(key, true) && rig.device->state().track.uri == list[0] && rig.device->state().nextTracks[0].uri == list[3],
            "an update without the playing track is kept out");
    }
    {
        Rig rig;
        rig.ready();
        rig.command(transferCommand(transferState(tracks(4), 0, 0, false, rig.clock.unixMs())));
        rig.steps(10);
        rig.player.seek(rig.device->state().durationMs - kPreloadAheadMs + 1000);
        rig.steps(5);
        check(rig.player.preloads.size() == 1 && rig.player.preloads[0] == fakeTrackUri(2), "the next track preloads");
        std::string queued = fakeTrackUri(9);
        rig.device->queueFromPage(queued);
        rig.steps(5);
        check(rig.player.preloads.size() == 2 && rig.player.preloads[1] == queued, "a queue edit in the last 30 s preloads the new next track");
        rig.steps(10);
        check(rig.player.preloads.size() == 2, "and the same next track isn't preloaded twice");
    }
}

bool anyLine(const Rig& rig, const std::string& part)
{
    for (auto& line : rig.logs)
        if (line.find(part) != std::string::npos)
            return true;
    return false;
}

size_t countLines(const Rig& rig, const std::string& part)
{
    size_t count = 0;
    for (auto& line : rig.logs)
        count += line.find(part) != std::string::npos;
    return count;
}

// A cluster update that echoes this device as the active one, with a player state whose track
// carries a string map.
std::vector<uint8_t> clusterWithProvidedTrack(Rig& rig, const std::vector<std::pair<std::string, std::string>>& metadata)
{
    ProtoWriter provided;
    provided.string(1, fakeTrackUri(1));
    provided.string(6, "context");
    for (auto& pair : metadata) {
        ProtoWriter entry;
        entry.string(1, pair.first);
        entry.string(2, pair.second);
        provided.message(3, entry);
    }
    auto cluster = encodeFakeCluster(kDeviceId, rig.clock.unixMs(), rig.spotify.allDevices(), &provided.data());
    ProtoWriter wrapped;
    wrapped.bytes(1, cluster);
    wrapped.varint(2, 2);
    return wrapped.data();
}

// What the three video probes do on a device: nothing by default, key names with
// CONNECT_VIDEO_SHAPE, the announce and the first state's shape with CONNECT_VIDEO_TYPES.
void videoProbes()
{
    const std::string secret = "FAKE-BEARER-TOKEN-0123456789";
    std::vector<std::pair<std::string, std::string>> metadata = { { "media.type", secret }, { "is_explicit", "false" }, { "context_uri", "spotify:playlist:0000000000000000000099" } };
    auto drive = [&](Rig& rig) {
        rig.ready();
        rig.command(transferCommand(transferState(tracks(3), 0, 0, false, rig.clock.unixMs(), { }, "", metadata)));
        rig.steps(20);
        auto update = clusterWithProvidedTrack(rig, { { "actions.skipping", secret }, { "media.type", secret } });
        rig.message("hm://connect-state/v1/cluster", update, true);
        rig.message("hm://connect-state/v1/cluster", update, false);
        std::string list = "{\"tracks\":[{\"uri\":\"" + fakeTrackUri(4) + "\",\"uid\":\"p0\",\"metadata\":{\"play.key\":\"" + secret + "\"}}]}";
        rig.command("{\"endpoint\":\"play\",\"context\":{\"uri\":\"spotify:album:0000000000000000000042\",\"pages\":[" + list + "]},\"options\":{\"skip_to\":{\"track_index\":0}}}");
        rig.steps(10);
    };
    auto anyPut = [](const Rig& rig, const std::string& part) {
        for (auto& body : rig.spotify.putBodies)
            if (body.find(part) != std::string::npos)
                return true;
        return false;
    };

    Rig plain;
    drive(plain);
    check(!anyLine(plain, "shape:") && !plain.spotify.putBodies.empty() && !anyPut(plain, "video/") && anyPut(plain, "audio/episode"),
        "probes off: no shape line, and the PUTs announce the audio types only");

    Rig keys(true, true, false);
    drive(keys);
    check(anyLine(keys, "shape: map key media.type (transfer current track)") && anyLine(keys, "shape: map key is_explicit (transfer current track)")
            && anyLine(keys, "shape: map key actions.skipping (cluster player state track)") && anyLine(keys, "shape: map key play.key (play command context track)"),
        "CONNECT_VIDEO_SHAPE: key names from the transfer, the cluster and the play command");
    check(countLines(keys, "shape: map key media.type") == 1 && countLines(keys, "shape: map key actions.skipping") == 1, "CONNECT_VIDEO_SHAPE: a name once per session across messages");
    check(!anyLine(keys, "FAKE") && !anyLine(keys, "BEARER") && !anyLine(keys, "false") && !anyLine(keys, "playlist:0000"), "CONNECT_VIDEO_SHAPE: no value in the log");
    check(!anyLine(keys, "transfer playback") && !anyLine(keys, "first player state") && !anyPut(keys, "video/"), "CONNECT_VIDEO_SHAPE alone neither announces nor prints the state's shape");

    Rig types(true, false, true);
    drive(types);
    check(anyPut(types, "video/track") && anyPut(types, "video/episode") && anyPut(types, "audio/track"), "CONNECT_VIDEO_TYPES: the PUTs announce the video types beside the audio ones");
    check(countLines(types, "shape: transfer playback: ") == 1 && countLines(types, "shape: first player state after the transfer: ") == 1, "CONNECT_VIDEO_TYPES: the transfer's playback and the first state, once");
    check(!anyLine(types, "shape: map key") && !anyLine(types, "FAKE") && !anyLine(types, "BEARER"), "CONNECT_VIDEO_TYPES alone prints no key name and no value");
}

// The console's clock is 6 s behind the service's. What the device reports to the phone and how far it moves
// a transfer on both go by the service's time.
void clockSkew()
{
    const int64_t behind = 6000;
    {
        Timing timing { behind, true };
        Rig rig(true, false, false, &timing);
        check(rig.ready(), "a rig with the service's clock in front signs in");
        rig.sampleServerTime();
        int64_t offset = rig.corrected.unixOffsetMs();
        check(offset > behind - 100 && offset < behind + 100, "the offset is the 6 s the console is behind, within 100 ms", std::to_string(offset));
        check(rig.logged("clock: console unix ") == 1 && rig.logged("clock: server time settled") == 1, "the log has the clock line once and says when it settled");
        check(rig.logged("state: position ") >= 1, "a state PUT logs its position");
        size_t lines = rig.logged("state: position ");
        auto list = tracks(4);
        uint64_t serverNow = rig.clock.unixMs() + behind;
        rig.command(transferCommand(transferState(list, 0, 10000, false, serverNow - 2000)));
        check(near(rig.device->position(), 12000, 200), "a transfer sent 2 s ago by the service's clock moves on 2 s", std::to_string(rig.device->position()));
        rig.steps(20);
        uint64_t before = rig.clock.unixMs() + behind;
        rig.command("{\"endpoint\":\"pause\"}");
        rig.steps(20);
        uint64_t after = rig.clock.unixMs() + behind;
        const SeenPut& put = rig.lastPut();
        check(put.timestamp + 100 >= before && put.timestamp <= after + 100, "the state's timestamp is the service's time within 100 ms",
            std::to_string(static_cast<int64_t>(put.timestamp) - static_cast<int64_t>(before)) + " after " + std::to_string(after - before) + " ms");
        check(put.clientTimestamp + 100 >= before && put.clientTimestamp <= after + 100, "and so is the client timestamp");
        check(rig.logged("state: position ") <= lines + 1, "the position line is not logged on every PUT", std::to_string(rig.logged("state: position ") - lines));
        rig.clock.advance(11000);
        rig.command("{\"endpoint\":\"resume\"}");
        rig.steps(5);
        size_t last = rig.logged("state: position ");
        check(last > lines && rig.logs.back().size() > 0, "and it comes again after 10 s", std::to_string(last - lines));
        int64_t said = 0;
        for (auto& line : rig.logs) {
            size_t at = line.find(", offset applied ");
            if (line.compare(0, 16, "state: position ") == 0 && at != std::string::npos)
                said = atoll(line.c_str() + at + 17);
        }
        check(said > behind - 100 && said < behind + 100, "the position line says the offset applied", std::to_string(said));
        // A position the phone extrapolates: the PUT's position as of its timestamp plus the service's time since.
        check(rig.lastPut().timestamp + 100 >= rig.clock.unixMs() + behind - 400, "the last PUT's timestamp is not 6 s old");
    }
    {
        Timing timing { behind, false };
        Rig rig(true, false, false, &timing);
        rig.ready();
        rig.sampleServerTime();
        check(rig.corrected.unixOffsetMs() == 0 && rig.serverClock.known(), "with the correction off the clock is the console's and the offset is still read");
        check(rig.logged("clock: console unix ") == 1, "and the clock line is still logged");
        uint64_t serverNow = rig.clock.unixMs() + behind;
        rig.command(transferCommand(transferState(tracks(4), 0, 10000, false, serverNow - 2000)));
        check(near(rig.device->position(), 10000, 200), "off, a transfer from the service's time loses the skew", std::to_string(rig.device->position()));
        rig.steps(20);
        check(rig.lastPut().timestamp <= rig.clock.unixMs() + 100 && rig.lastPut().timestamp + 1000 >= rig.clock.unixMs(),
            "and the PUT carries the console's time, 6 s behind the service's");
    }
}

int main()
{
    signIn();
    transferAndCommands();
    playAndContexts();
    pageCommands();
    showCommands();
    sleepTransferAndQueue();
    ownCommandKeys();
    pageTransfer();
    deviceNames();
    deviceNamesElsewhere();
    queueOrder();
    relayRaces();
    volumeIgnored();
    echoes();
    failures_();
    playerProblems();
    lookupsAndForget();
    loadLatency();
    videoProbes();
    clockSkew();
    printf("%s\n", failures ? "some failed" : "all passed");
    return failures ? 1 : 0;
}
