// The fake driver against the state machine and the bridge's JSON, plus the fakes the protocol
// code will be tested with and the thread table.

#include "ConnectModel.h"
#include "FakeDriver.h"
#include "IdleDriver.h"
#include "check.h"
#include "fake/FakeAudioSink.h"
#include "fake/FakeClock.h"
#include "fake/FakeExecutor.h"
#include "fake/FakeHttpClient.h"
#include "fake/FakeNet.h"
#include "fake/FakeRandom.h"
#include "fake/FakeStorage.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace App;
namespace C = Biscotti::Connect;

namespace {

C::CommandRequest request(C::Command command, double number = 0, bool flag = false, std::string text = {})
{
    C::CommandRequest r;
    r.command = command;
    r.number = number;
    r.flag = flag;
    r.text = std::move(text);
    return r;
}

std::string types(const std::vector<C::Event>& events)
{
    std::string out;
    for (auto& event : events)
        out += (out.empty() ? "" : ",") + event.type;
    return out;
}

void bridgeShapes()
{
    C::Snapshot nothing;
    check(C::snapshotJSON(nothing)
            == "{\"state\":\"unpaired\",\"pairingText\":null,\"track\":null,\"positionMs\":0,\"queue\":[],\"shuffle\":false,\"repeat\":\"off\",\"error\":null,\"devices\":[],\"liked\":{},\"queueAt\":-1,\"elsewhere\":null,\"sleep\":{\"mode\":\"off\",\"endsInMs\":0,\"minutes\":0},\"pairingCode\":null,\"deviceName\":\"\",\"retryInMs\":0,\"settings\":{\"quality\":160,\"normalize\":true,\"lyrics\":true,\"gamepad\":false,\"soundsForced\":false,\"kept\":false,\"locked\":[]},\"account\":\"\",\"loginSaveFailed\":false,\"playback\":\"unpaired\"}",
        "an empty snapshot's JSON", C::snapshotJSON(nothing));

    C::Snapshot full;
    full.state = "playing";
    full.pairingText = "Open it";
    full.hasTrack = true;
    full.track = { "id:1", "A \"quoted\" title", "Back\\slash", "Tab\there", "http://x/y.jpg", 1234, "", "", "track", "", "", "", "" };
    full.positionMs = 99;
    full.queue = { full.track, { "id:2", "Two", "B", "C", "", 5, "", "", "track", "", "", "", "" } };
    full.shuffle = true;
    full.repeat = "context";
    full.error = "bad";
    full.devices = { { "d1", "Kitchen \"speaker\"", "speaker", true }, { "d2", "Phone", "smartphone", false } };
    full.liked = { "id:1", "id:\"2" };
    auto json = C::snapshotJSON(full);
    check(json
            == "{\"state\":\"playing\",\"pairingText\":\"Open it\",\"track\":{\"id\":\"id:1\",\"title\":\"A \\\"quoted\\\" title\",\"artist\":\"Back\\\\slash\","
               "\"album\":\"Tab\\u0009here\",\"artistUri\":\"\",\"albumUri\":\"\",\"artUrl\":\"http://x/y.jpg\",\"thumbUrl\":\"\",\"durationMs\":1234,\"uid\":\"\",\"provider\":\"\",\"kind\":\"track\",\"show\":\"\",\"description\":\"\"},\"positionMs\":99,\"queue\":["
               "{\"id\":\"id:1\",\"title\":\"A \\\"quoted\\\" title\",\"artist\":\"Back\\\\slash\",\"album\":\"Tab\\u0009here\",\"artistUri\":\"\",\"albumUri\":\"\",\"artUrl\":\"http://x/y.jpg\",\"thumbUrl\":\"\",\"durationMs\":1234,\"uid\":\"\",\"provider\":\"\",\"kind\":\"track\",\"show\":\"\",\"description\":\"\"},"
               "{\"id\":\"id:2\",\"title\":\"Two\",\"artist\":\"B\",\"album\":\"C\",\"artistUri\":\"\",\"albumUri\":\"\",\"artUrl\":\"\",\"thumbUrl\":\"\",\"durationMs\":5,\"uid\":\"\",\"provider\":\"\",\"kind\":\"track\",\"show\":\"\",\"description\":\"\"}],"
               "\"shuffle\":true,\"repeat\":\"context\",\"error\":\"bad\","
               "\"devices\":[{\"id\":\"d1\",\"name\":\"Kitchen \\\"speaker\\\"\",\"kind\":\"speaker\",\"active\":true,\"volume\":null},"
               "{\"id\":\"d2\",\"name\":\"Phone\",\"kind\":\"smartphone\",\"active\":false,\"volume\":null}],"
               "\"liked\":{\"id:1\":true,\"id:\\\"2\":true},\"queueAt\":-1,\"elsewhere\":null,\"sleep\":{\"mode\":\"off\",\"endsInMs\":0,\"minutes\":0},\"pairingCode\":null,\"deviceName\":\"\",\"retryInMs\":0,\"settings\":{\"quality\":160,\"normalize\":true,\"lyrics\":true,\"gamepad\":false,\"soundsForced\":false,\"kept\":false,\"locked\":[]},\"account\":\"\",\"loginSaveFailed\":false,\"playback\":\"unpaired\"}",
        "a full snapshot's JSON, escaped", json);

    check(C::eventFor("state", full).json == "{\"state\":\"playing\"}", "state event");
    check(C::eventFor("pairing", full).json == "{\"text\":\"Open it\"}" && C::eventFor("pairing", nothing).json == "{\"text\":null}", "pairing event");
    check(C::eventFor("track", nothing).json == "{\"track\":null}", "track event without a track");
    check(C::eventFor("position", full).json == "{\"positionMs\":99,\"durationMs\":1234}", "position event");
    check(C::eventFor("position", nothing).json == "{\"positionMs\":0,\"durationMs\":0}", "position event without a track");
    check(C::eventFor("queue", nothing).json == "{\"queue\":[],\"at\":-1}", "queue event");
    check(C::eventFor("volume", full).json.empty(), "there's no volume event");
    check(C::eventFor("devices", nothing).json == "{\"devices\":[]}", "devices event");
    check(C::eventFor("liked", full).json == "{\"liked\":{\"id:1\":true,\"id:\\\"2\":true}}", "liked event");
    check(C::eventFor("mode", full).json == "{\"shuffle\":true,\"repeat\":\"context\"}", "mode event");
    check(C::eventFor("error", full).json == "{\"error\":\"bad\",\"retryInMs\":0}" && C::eventFor("error", nothing).json == "{\"error\":null,\"retryInMs\":0}", "error event");
    full.retryInMs = 4000;
    check(C::eventFor("error", full).json == "{\"error\":\"bad\",\"retryInMs\":4000}", "error event carries the retry wait");
    check(C::eventFor("nonsense", full).json.empty(), "an unknown event has no detail");

    check(C::capabilityJSON()
            == "{\"version\":6,\"commands\":[\"play\",\"pause\",\"seek\",\"next\",\"previous\",\"shuffle\",\"repeat\",\"like\",\"forgetAccount\",\"playContext\",\"addToQueue\",\"removeFromQueue\",\"moveInQueue\",\"clearQueue\",\"playNext\","
               "\"playQueued\",\"transfer\",\"sleepTimer\",\"pairWithCode\",\"setSetting\",\"retryNow\",\"video\",\"catalog\"]}",
        "the capability's JSON", C::capabilityJSON());

    // Arguments the bridge refuses before the driver sees them.
    check(C::refusal(request(C::Command::Seek, -1)) != "" && C::refusal(request(C::Command::Seek, 1e12)) != ""
            && C::refusal(request(C::Command::Seek, NAN)) != "" && C::refusal(request(C::Command::Seek, 0)) == "",
        "seek's range");
    check(C::refusal(request(C::Command::Like)) != "" && C::refusal(request(C::Command::Like, 0, true, std::string(300, 'a'))) != ""
            && C::refusal(request(C::Command::Like, 0, true, "spotify:track:x")) == "",
        "like takes a track id");
    check(C::refusal(request(C::Command::Repeat, 0, false, "off")) == "" && C::refusal(request(C::Command::Repeat, 0, false, "track")) == ""
            && C::refusal(request(C::Command::Repeat, 0, false, "all")) != "" && C::refusal(request(C::Command::Repeat)) != "",
        "repeat's modes");
    check(C::refusal(request(C::Command::Play)) == "", "play takes nothing");
    check(C::refusal(request(C::Command::SetSetting, 320, false, "quality")) == "" && C::refusal(request(C::Command::SetSetting, 128, false, "quality")) != ""
            && C::refusal(request(C::Command::SetSetting, 0, false, "normalize")) == "" && C::refusal(request(C::Command::SetSetting, 2, false, "lyrics")) != ""
            && C::refusal(request(C::Command::SetSetting, NAN, false, "lyrics")) != "" && C::refusal(request(C::Command::SetSetting, 1, false, "name")) != "" && C::refusal(request(C::Command::SetSetting, 1, false, "gamepad")) == "" && C::refusal(request(C::Command::SetSetting, 2, false, "gamepad")) != ""
            && C::refusal(request(C::Command::SetSetting, 1)) != "",
        "setSetting takes quality 96, 160 or 320, normalize and lyrics 0 or 1, and nothing else");
    {
        C::Snapshot lead;
        check(C::snapshotJSON(lead).find("lyricLeadMs") == std::string::npos, "the snapshot leaves lyricLeadMs out when it is 500");
        lead.settings.lyricLeadMs = 0;
        check(C::snapshotJSON(lead).find("\"kept\":false,\"lyricLeadMs\":0,\"locked\"") != std::string::npos, "the snapshot carries an explicit 0");
        lead.settings.lyricLeadMs = 600;
        check(C::snapshotJSON(lead).find("\"kept\":false,\"lyricLeadMs\":600,\"locked\"") != std::string::npos, "the snapshot carries lyricLeadMs when it is set");
    }
    {
        C::Snapshot shown;
        shown.settings.quality = 320;
        shown.settings.normalize = false;
        shown.settings.soundsForced = true;
        shown.settings.locked = { "lyrics" };
        shown.account = "someone";
        std::string json = C::snapshotJSON(shown);
        check(json.find("\"settings\":{\"quality\":320,\"normalize\":false,\"lyrics\":true,\"gamepad\":false,\"soundsForced\":true,\"kept\":false,\"locked\":[\"lyrics\"]}") != std::string::npos
                && json.find("\"account\":\"someone\"") != std::string::npos,
            "the snapshot carries the settings and the account", json);
        check(C::eventFor("settings", shown).json == "{\"settings\":{\"quality\":320,\"normalize\":false,\"lyrics\":true,\"gamepad\":false,\"soundsForced\":true,\"kept\":false,\"locked\":[\"lyrics\"]}}"
                && C::eventFor("account", shown).json == "{\"account\":\"someone\",\"loginSaveFailed\":false}",
            "the settings and account events say what changed");
    }

    // Version 4's fields and commands.
    C::Snapshot four;
    four.hasTrack = true;
    four.track.id = "spotify:episode:x";
    four.track.kind = "episode";
    four.track.show = "A Show";
    four.track.description = std::string(5000, 'n');
    four.queue = { four.track };
    four.queue[0].uid = "u1";
    four.queue[0].provider = "queue";
    four.queueAt = 0;
    four.devices = { { "d1", "Speaker", "speaker", true } };
    four.devices[0].volume = 40;
    four.hasElsewhere = true;
    four.elsewhere.deviceId = "d1";
    four.elsewhere.deviceName = "Speaker";
    four.elsewhere.deviceKind = "speaker";
    four.elsewhere.paused = true;
    four.sleep.mode = "timer";
    four.sleep.endsInMs = 60000;
    four.sleep.minutes = 15;
    four.pairingCode.code = "ABCD";
    four.pairingCode.url = "https://spotify.com/pair";
    four.pairingCode.status = "waiting";
    auto fourJson = C::snapshotJSON(four);
    check(fourJson.find("\"kind\":\"episode\",\"show\":\"A Show\",\"description\":\"" + std::string(4096, 'n') + "\"}") != std::string::npos,
        "an episode's show and notes, the notes cut at 4096");
    check(fourJson.find("\"uid\":\"u1\",\"provider\":\"queue\"") != std::string::npos && fourJson.find("\"queueAt\":0") != std::string::npos,
        "a queue entry's uid and provider, and queueAt");
    check(fourJson.find("\"active\":true,\"volume\":40}") != std::string::npos, "another device's volume");
    check(C::eventFor("elsewhere", four).json
            == "{\"elsewhere\":{\"deviceId\":\"d1\",\"deviceName\":\"Speaker\",\"deviceKind\":\"speaker\",\"track\":null,\"paused\":true}}",
        "elsewhere event", C::eventFor("elsewhere", four).json);
    check(C::eventFor("elsewhere", nothing).json == "{\"elsewhere\":null}", "elsewhere event with nothing elsewhere");
    check(C::eventFor("sleep", four).json == "{\"sleep\":{\"mode\":\"timer\",\"endsInMs\":60000,\"minutes\":15}}", "sleep event",
        C::eventFor("sleep", four).json);
    check(C::eventFor("pairingCode", four).json
            == "{\"pairingCode\":{\"code\":\"ABCD\",\"url\":\"https://spotify.com/pair\",\"link\":\"\",\"expiresInMs\":0,\"status\":\"waiting\"}}",
        "pairingCode event", C::eventFor("pairingCode", four).json);
    check(C::eventFor("pairingCode", nothing).json == "{\"pairingCode\":null}", "pairingCode event when it isn't running");
    check(C::eventFor("queue", four).json.find(",\"at\":0}") != std::string::npos, "the queue event carries at");
    check(C::refusal(request(C::Command::RemoveFromQueue)) != "" && C::refusal(request(C::Command::RemoveFromQueue, 0, false, "u1")) == ""
            && C::refusal(request(C::Command::PlayQueued, 0, false, std::string(65, 'u'))) != "",
        "removeFromQueue and playQueued take a uid");
    check(C::refusal(request(C::Command::MoveInQueue, -1, false, "u1")) == "" && C::refusal(request(C::Command::MoveInQueue, 0, false, "u1")) != ""
            && C::refusal(request(C::Command::MoveInQueue, 1.5, false, "u1")) != "" && C::refusal(request(C::Command::MoveInQueue, 81, false, "u1")) != ""
            && C::refusal(request(C::Command::MoveInQueue, NAN, false, "u1")) != "" && C::refusal(request(C::Command::MoveInQueue, 1)) != "",
        "moveInQueue's places");
    check(C::refusal(request(C::Command::PlayNext, 0, false, "spotify:episode:x")) == "" && C::refusal(request(C::Command::PlayNext, 0, false, "x")) != "",
        "playNext takes a uri");
    check(C::refusal(request(C::Command::Transfer)) == "" && C::refusal(request(C::Command::Transfer, 0, false, std::string(200, 'd'))) != "",
        "transfer takes an id or nothing");
    check(C::refusal(request(C::Command::SleepTimer, 15)) == "" && C::refusal(request(C::Command::SleepTimer, -1)) == ""
            && C::refusal(request(C::Command::SleepTimer, 0)) == "" && C::refusal(request(C::Command::SleepTimer, -2)) != ""
            && C::refusal(request(C::Command::SleepTimer, 181)) != "" && C::refusal(request(C::Command::SleepTimer, 2.5)) != ""
            && C::refusal(request(C::Command::SleepTimer, NAN)) != "",
        "sleepTimer's minutes");
}

void driverWalk()
{
    FakeStorage storage;
    storage.write(kCredentialFile, "x");
    FakeDriver driver("Nintendo Wii U", &storage);
    check(driver.snapshot().deviceName == "Nintendo Wii U", "the fake driver's snapshot carries the device name");
    check(driver.snapshot().state == "unpaired" && driver.takeEvents().empty(), "it starts unpaired with no events");

    driver.startPairing();
    auto snapshot = driver.snapshot();
    check(snapshot.state == "pairing" && snapshot.pairingText == "Open Spotify on your phone and choose Nintendo Wii U", "pairing shows what to do on the phone", snapshot.pairingText);
    check(types(driver.takeEvents()) == "state,pairing", "pairing's events");
    check(driver.takeEvents().empty(), "events are taken once");

    check(!driver.command(request(C::Command::Play)), "play is refused before anyone is connected");
    check(!driver.command(request(C::Command::Seek, 5)) && !driver.command(request(C::Command::Next)), "seek and next too");

    driver.simulatePhonePaired();
    snapshot = driver.snapshot();
    check(snapshot.state == "idle" && snapshot.hasTrack && snapshot.queue.size() == 3 && snapshot.pairingText.empty(), "a paired phone gives idle, a track and a queue");
    check(types(driver.takeEvents()) == "state,state,pairing,queue,track,position", "the pairing events in order");

    check(driver.command(request(C::Command::Play)) && driver.snapshot().state == "playing", "play");
    driver.takeEvents();
    driver.tick(1000);
    driver.takeEvents();
    driver.tick(3500);
    check(driver.snapshot().positionMs == 2500, "the position moves with the clock", std::to_string(driver.snapshot().positionMs));
    check(types(driver.takeEvents()) == "position", "a position event about once a second");
    driver.tick(3700);
    check(driver.takeEvents().empty() && driver.snapshot().positionMs == 2700, "and not more often");

    check(driver.command(request(C::Command::Pause)) && driver.snapshot().state == "paused", "pause");
    driver.takeEvents();
    driver.tick(9000);
    check(driver.snapshot().positionMs == 2700, "a paused track stands still");
    check(driver.command(request(C::Command::Seek, 100000)) && driver.snapshot().positionMs == 100000, "seek while paused");
    check(driver.command(request(C::Command::Seek, 5e7)) && driver.snapshot().positionMs == 200000, "seek past the end stops at the end");
    check(driver.command(request(C::Command::Play)) && driver.snapshot().state == "playing", "play from paused resumes");
    check(!driver.command(request(C::Command::Seek, -5)), "a bad seek is refused");

    driver.takeEvents();
    check(driver.command(request(C::Command::Next)) && driver.snapshot().track.id == "fake:2" && driver.snapshot().positionMs == 0, "next");
    check(types(driver.takeEvents()) == "queue,track,position", "next's events");
    check(driver.command(request(C::Command::Previous)) && driver.snapshot().track.id == "fake:1", "previous");
    check(driver.command(request(C::Command::Previous)) && driver.snapshot().track.id == "fake:3", "previous from the first wraps");
    driver.command(request(C::Command::Repeat, 0, false, "track"));
    driver.tick(10000);
    driver.tick(10000 + 240000);
    check(driver.snapshot().track.id == "fake:3" && driver.snapshot().state == "playing", "repeat track starts the same track again");
    driver.command(request(C::Command::Repeat, 0, false, "off"));
    driver.tick(10000 + 240000 + 240000);
    check(driver.snapshot().state == "idle" && driver.snapshot().track.id == "fake:1", "the end of the queue with repeat off stops");

    driver.takeEvents();
    check(driver.command(request(C::Command::Like, 0, true, "fake:1")) && driver.snapshot().liked == std::vector<std::string> { "fake:1" }, "like");
    check(driver.command(request(C::Command::Shuffle, 0, true)) && driver.snapshot().shuffle, "shuffle");
    check(driver.command(request(C::Command::Repeat, 0, false, "context")) && driver.snapshot().repeat == "context", "repeat");
    check(types(driver.takeEvents()) == "liked,mode,mode", "their events");
    check(driver.command(request(C::Command::Like, 0, false, "fake:1")) && driver.snapshot().liked.empty(), "unlike");

    check(driver.command(request(C::Command::ForgetAccount)), "forget the account");
    snapshot = driver.snapshot();
    check(snapshot.state == "unpaired" && !snapshot.hasTrack && snapshot.queue.empty(), "forgetting goes back to unpaired with nothing loaded");
    check(storage.wiped() && !storage.exists(kCredentialFile), "and wipes the credential");
    check(!driver.command(request(C::Command::Play)), "play is refused again");

    FakeDriver failing("Nintendo Wii U");
    failing.startPairing();
    failing.fail("the network went away");
    check(failing.snapshot().state == "error" && failing.snapshot().error == "the network went away", "a failure shows the error");
    check(failing.state() == State::Error, "and the state machine says error");
}

void fakes()
{
    FakeClock clock;
    clock.sleepMs(250);
    check(clock.monotonicMs() == 250 && clock.unixMs() == 1700000000250ull, "the fake clock moves when it sleeps");

    FakeRandom a, b, c(7);
    uint8_t x[16], y[16], z[16];
    a.fill(x, 16);
    b.fill(y, 16);
    c.fill(z, 16);
    check(!memcmp(x, y, 16) && memcmp(x, z, 16), "the fake random repeats for a seed");
    a.setFailing(true);
    check(!a.fill(x, 16), "and can fail");

    FakeUdpSocket udp;
    check(!udp.sendTo({ "1.2.3.4", 5 }, nullptr, 0), "a closed UDP socket sends nothing");
    udp.open(5353);
    udp.joinGroup("224.0.0.251", "");
    udp.deliver({ "10.0.0.2", 5353 }, "hello");
    uint8_t buffer[64];
    Endpoint from;
    check(udp.receive(buffer, sizeof(buffer), from, 10) == 5 && from.address == "10.0.0.2" && udp.receive(buffer, sizeof(buffer), from, 10) == 0, "UDP receive, then a timeout");
    check(udp.groups().size() == 1 && udp.port() == 5353, "UDP bound and joined");

    FakeTcpListener listener;
    listener.listen(0);
    check(listener.port() != 0 && !listener.accept(1), "a listener with no one waiting");
    auto stream = std::make_unique<FakeTcpStream>();
    auto* raw = stream.get();
    raw->feed("GET /");
    listener.connect(std::move(stream));
    auto accepted = listener.accept(1);
    check(accepted && accepted->read(buffer, 3, 1) == 3 && accepted->read(buffer, 10, 1) == 2 && accepted->read(buffer, 10, 1) == 0, "a TCP stream reads what was fed");
    accepted->write(reinterpret_cast<const uint8_t*>("ok"), 2);
    check(raw->written() == "ok", "and keeps what was written");
    accepted->close();
    check(accepted->read(buffer, 1, 1) == -1, "a closed stream errors");

    FakeHttpClient http;
    http.answer("https://example.invalid/a", 200, "body");
    HttpClientRequest get;
    get.url = "https://example.invalid/a";
    HttpClientResponse answer;
    check(http.perform(get, answer) && answer.status == 200 && answer.body == "body" && http.requests().size() == 1, "the fake HTTP answers a known URL");
    get.url = "https://example.invalid/b";
    check(!http.perform(get, answer) && answer.status == 0 && !answer.error.empty(), "and fails an unknown one");

    FakeAudioSink sink(100);
    check(!sink.open(0, 2) && sink.open(44100, 2), "the sink opens for a rate and channels");
    int16_t samples[300] = { };
    check(sink.write(samples, 150) == 100 && sink.space() == 0, "the sink takes what fits");
    sink.drain(40);
    check(sink.playedFrames() == 0, "nothing plays until play()");
    sink.play();
    sink.drain(40);
    check(sink.playedFrames() == 40 && sink.space() == 40, "played frames count what the speakers took");
}

void threads()
{
    // The rows, against the Biscotti README's thread table.
    check(rowInfo(Row::Engine).core == 1, "the engine row is on core 1");
    check(rowInfo(Row::Network).core == 0, "network is on core 0");
    check(rowInfo(Row::Decode).core == 2, "decode is on core 2");
    check(rowInfo(Row::Audio).core == 0 && rowInfo(Row::Storage).core == 2, "audio feed on core 0, storage on core 2");
    std::set<std::string> names;
    for (auto& info : kRows) {
        names.insert(info.name);
        check(info.priority >= 0 && info.priority <= 31 && info.core >= 0 && info.core <= 2, "a row's core and priority are in range", info.name);
    }
    check(names.size() == std::size(kRows), "row names are different");
    check(rowInfo(Row::Decode).priority == 15 && rowInfo(Row::Network).priority == 16 && rowInfo(Row::Storage).priority == 20, "priorities match the table");

    FakeExecutor executor;
    std::string order;
    executor.post(Row::Network, [&] {
        order += "n";
        executor.post(Row::Decode, [&] { order += "d"; });
    });
    executor.post(Row::Engine, [&] { order += "e"; });
    check(executor.pending(Row::Network) == 1 && executor.pending(Row::Decode) == 0, "jobs wait for their row");
    check(executor.runAll() == 3 && order == "end", "runAll runs every row, and what the jobs post", order);
    check(executor.posted().size() == 3 && executor.posted()[2] == Row::Decode, "the rows jobs were posted to are kept");
    executor.stop();
    check(!executor.post(Row::Engine, [] { }), "a stopped executor takes nothing");
}

// A driver that answers every catalog request, to see that the screensaver's wrapper passes them on.
class CatalogDriver final : public AppDriver {
public:
    bool command(const C::CommandRequest&) override { return true; }
    C::Snapshot snapshot() override { return { }; }
    std::vector<C::Event> takeEvents() override { return { }; }
    uint32_t catalog(const C::CatalogRequest& request) override
    {
        kinds.push_back(request.kind);
        return static_cast<uint32_t>(kinds.size());
    }
    void start() override { }
    void tick(uint64_t) override { }

    std::vector<std::string> kinds;
};

void idleWrapper()
{
    CatalogDriver inner;
    IdleDriver idle(inner, nullptr);
    C::Driver& bridge = idle;
    const char* kinds[] = { "browse", "liked", "albums", "artists", "shows", "playlists", "search" };
    uint32_t last = 0;
    for (const char* kind : kinds) {
        C::CatalogRequest r;
        r.kind = kind;
        r.query = "ab";
        last = bridge.catalog(r);
    }
    check(last == 7 && inner.kinds.size() == 7 && inner.kinds[0] == "browse" && inner.kinds[6] == "search",
        "the idle wrapper passes every catalog request to the app's driver and its ids back", std::to_string(last));
    check(IdleDriver::audioPlayingAfter("{\"state\":\"buffering\"}", false) && !IdleDriver::audioPlayingAfter("{\"state\":\"paused\"}", true)
            && IdleDriver::audioPlayingAfter("{\"state\":\"reconnecting\"}", true) && !IdleDriver::audioPlayingAfter("{\"state\":\"unavailable\"}", false),
        "the idle wrapper keeps audio playing through buffering, reconnecting and a skipped track");
    FakeDriver fake("Nintendo Wii U");
    C::CatalogRequest r;
    r.kind = "browse";
    check(fake.catalog(r) == 0, "the fake driver refuses catalog requests");
    C::Settings start;
    start.locked = { "lyrics" };
    fake.setSettings(start);
    fake.takeEvents();
    check(fake.command(request(C::Command::SetSetting, 320, false, "quality")) && fake.snapshot().settings.quality == 320
            && fake.command(request(C::Command::SetSetting, 0, false, "normalize")) && !fake.snapshot().settings.normalize,
        "the fake driver takes the quality and loudness settings");
    check(!fake.command(request(C::Command::SetSetting, 0, false, "lyrics")) && fake.snapshot().settings.lyrics,
        "the fake driver leaves a setting env.txt sets alone");
    auto settingsEvents = fake.takeEvents();
    check(settingsEvents.size() == 2 && settingsEvents[0].type == "settings", "each taken setting is one settings event");
}

// A page that loads again during a song: what came before it is in its snapshot, except the
// playing track's lyrics, which only come as events.
void keptAtInstall()
{
    std::vector<C::Event> before = { { "position", "{}" }, { "lyricsState", "{\"state\":\"ready\"}" }, { "lyrics", "{\"lines\":[]}" },
        { "catalog", "{\"id\":3}" }, { "queue", "{}" } };
    auto kept = C::eventsKeptAtInstall(before);
    check(kept.size() == 2 && kept[0].type == "lyricsState" && kept[1].type == "lyrics" && kept[1].json == "{\"lines\":[]}",
        "a page installing the binding keeps the lyrics events from before it, in order", std::to_string(kept.size()));
}

} // namespace

int main()
{
    bridgeShapes();
    driverWalk();
    fakes();
    threads();
    idleWrapper();
    keptAtInstall();
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
