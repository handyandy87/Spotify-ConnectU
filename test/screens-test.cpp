// The GamePad page's parts with no engine in them: the switch, each page's address for the two
// screen sizes, where input goes, and two pages sharing one driver through DriverFanout.

#include "DriverFanout.h"
#include "FakeDriver.h"
#include "ScreenPages.h"
#include "check.h"

#include <string>
#include <vector>

using namespace App;
namespace C = Biscotti::Connect;

namespace {

const std::string kBase = "file:///vol/content/spotifyconnectu/index.html";

std::string types(const std::vector<C::Event>& events)
{
    std::string out;
    for (auto& event : events)
        out += (out.empty() ? "" : ",") + event.type;
    return out;
}

C::CommandRequest request(C::Command command)
{
    C::CommandRequest r;
    r.command = command;
    return r;
}

void theSwitch()
{
    check(!gamePadPageOn(nullptr), "unset leaves the GamePad page off");
    check(!gamePadPageOn("0"), "0 leaves it off");
    check(!gamePadPageOn("yes"), "anything but 1 leaves it off");
    check(gamePadPageOn("1"), "1 turns it on");
}

void addresses()
{
    Present::UiPageOptions ui;
    check(screenPageURL(kBase, ui, false, PageScreen::TV) == kBase, "off with no layout, the one page's address is as before",
        screenPageURL(kBase, ui, false, PageScreen::TV));
    ui.layout = "gamepad";
    check(screenPageURL(kBase, ui, false, PageScreen::TV) == kBase + "?view=gamepad", "off, CONNECT_LAYOUT still goes to the one page");
    check(screenPageURL(kBase, ui, true, PageScreen::TV) == kBase + "?view=tv&pad=1", "on, the TV page is told tv and that the GamePad has a page, whatever CONNECT_LAYOUT says",
        screenPageURL(kBase, ui, true, PageScreen::TV));
    ui.layout.clear();
    check(screenPageURL(kBase, ui, true, PageScreen::GamePad) == kBase + "?view=gamepad", "on, the GamePad page is told gamepad");
    ui.scale = 1.2;
    check(screenPageURL(kBase, ui, true, PageScreen::GamePad) == kBase + "?view=gamepad&scale=1.200", "the scale goes to both pages",
        screenPageURL(kBase, ui, true, PageScreen::GamePad));
    check(screenPageURL(kBase, ui, true, PageScreen::TV) == kBase + "?view=tv&scale=1.200&pad=1", "the TV page keeps the scale too");
    check(kGamePadPageWidth <= 900 && kGamePadPageHeight == 480, "the GamePad page is narrow enough for page.js's own gamepad pick");
}

void routing()
{
    check(inputPage(false, false) == PageScreen::TV, "off, the GamePad's input goes to the one page");
    check(inputPage(false, true) == PageScreen::TV, "off, the remotes go to the one page");
    check(inputPage(true, false) == PageScreen::GamePad, "on, the GamePad's touches and buttons go to the GamePad page");
    check(inputPage(true, true) == PageScreen::TV, "on, the remotes go to the TV page");
}

// The page's own controls follow the page they are attached to: m_pad is on the GamePad page once it
// has painted, and the other set is on the TV page. Before the first paint the GamePad's input is on
// the TV page too, so it takes the TV page's set.
void controls()
{
    // padTab, padUp, fromRemote
    check(!usesTvControls(false, false, false) && !usesTvControls(false, false, true), "with no GamePad page, the one page has the one set");
    check(usesTvControls(true, false, false), "GamePad page loading: the GamePad's buttons are on the TV page, so the TV page's set");
    check(usesTvControls(true, false, true), "GamePad page loading: the remotes' buttons the same");
    check(!usesTvControls(true, true, false), "GamePad page up: the GamePad's buttons take the GamePad page's set");
    check(usesTvControls(true, true, true), "GamePad page up: the remotes' buttons take the TV page's set");
}

// What a touch is taken back through to reach the page.
void touchMaps()
{
    check(touchMap(false, false) == TouchMap::FittedOnGamePad, "no GamePad page: the GamePad's touch goes through where the TV page was fitted");
    check(touchMap(false, true) == TouchMap::WholeTVPage, "no GamePad page: a remote's is on the TV page whole");
    check(touchMap(true, false) == TouchMap::GamePadPage, "GamePad page up: the GamePad's touch is on its own page");
    check(touchMap(true, true) == TouchMap::WholeTVPage, "GamePad page up: a remote's is on the TV page whole, not the fitted rect that is empty by then");
}

// Two pages on the fake driver: a command from either reaches the one driver, both see the same
// snapshot, and every event reaches both however their polls interleave.
void sharedState()
{
    FakeDriver fake("Nintendo Wii U");
    DriverFanout fanout(fake, 2);
    C::Driver& tv = fanout.port(0);
    C::Driver& pad = fanout.port(1);
    fake.start();
    fake.simulatePhonePaired();
    fake.tick(0);
    fake.tick(10000);
    auto tvFirst = tv.takeEvents();
    check(!tvFirst.empty(), "the TV page sees the pairing's events", types(tvFirst));
    auto padFirst = pad.takeEvents();
    check(types(padFirst) == types(tvFirst), "the GamePad page sees the same events, though the TV page pulled them first", types(padFirst));
    check(tv.snapshot().state == pad.snapshot().state, "both pages read one snapshot", tv.snapshot().state);
    std::string before = tv.snapshot().state;
    pad.command(request(before == "playing" ? C::Command::Pause : C::Command::Play));
    fake.tick(10100);
    std::string after = tv.snapshot().state;
    check(after != before, "a command from the GamePad page changes what the TV page reads", before + " -> " + after);
    auto padEvents = pad.takeEvents();
    auto tvEvents = tv.takeEvents();
    check(!tvEvents.empty() && types(tvEvents) == types(padEvents), "the command's events reach both pages", types(tvEvents) + " | " + types(padEvents));
    check(tv.takeEvents().empty() && pad.takeEvents().empty(), "a second pull gives nothing new to either");
}

// A driver that answers catalog requests with numbered ids and lets the test queue events.
class CatalogDriver : public C::Driver {
public:
    bool command(const C::CommandRequest&) override { return true; }
    C::Snapshot snapshot() override { return { }; }
    std::vector<C::Event> takeEvents() override
    {
        auto out = pending;
        pending.clear();
        return out;
    }
    uint32_t catalog(const C::CatalogRequest&) override { return ++last; }
    std::vector<C::Event> pending;
    uint32_t last { 0 };
};

void catalogAnswers()
{
    check(DriverFanout::catalogId("{\"id\":42,\"kind\":\"liked\"}") == 42, "an answer's id is read");
    check(DriverFanout::catalogId("{\"kind\":\"liked\",\"id\":4}") == 0, "an id that doesn't lead isn't");
    check(DriverFanout::catalogId("{\"id\":99999999999}") == 0, "an id past 32 bits isn't");
    check(DriverFanout::catalogId("") == 0, "an empty detail has none");

    CatalogDriver source;
    DriverFanout fanout(source, 2);
    C::Driver& tv = fanout.port(0);
    C::Driver& pad = fanout.port(1);
    C::CatalogRequest liked;
    liked.kind = "liked";
    uint32_t padAsked = pad.catalog(liked);
    uint32_t tvAsked = tv.catalog(liked);
    source.pending.push_back({ "catalog", "{\"id\":" + std::to_string(padAsked) + ",\"kind\":\"liked\"}" });
    source.pending.push_back({ "state", "{}" });
    source.pending.push_back({ "catalog", "{\"id\":" + std::to_string(tvAsked) + ",\"kind\":\"liked\"}" });
    source.pending.push_back({ "catalog", "{\"id\":77,\"kind\":\"liked\"}" });
    auto tvEvents = tv.takeEvents();
    auto padEvents = pad.takeEvents();
    check(types(padEvents) == "catalog,state,catalog", "the GamePad page gets its own answer, the state and the unasked one", types(padEvents));
    check(types(tvEvents) == "state,catalog,catalog", "the TV page gets the state, its own answer and the unasked one", types(tvEvents));
    check(padEvents.size() == 3 && padEvents[0].json.find("\"id\":" + std::to_string(padAsked) + ",") != std::string::npos,
        "the GamePad page's answer is the one it asked for");
    check(tvEvents.size() == 3 && tvEvents[1].json.find("\"id\":" + std::to_string(tvAsked) + ",") != std::string::npos,
        "the TV page's answer is the one it asked for");
}

void queueCap()
{
    CatalogDriver source;
    DriverFanout fanout(source, 2);
    for (size_t i = 0; i < DriverFanout::kMostQueued + 5; ++i)
        source.pending.push_back({ "progress", "{\"n\":" + std::to_string(i) + "}" });
    auto tvEvents = fanout.port(0).takeEvents();
    auto padEvents = fanout.port(1).takeEvents();
    check(tvEvents.size() == DriverFanout::kMostQueued, "a pull past the cap keeps the newest kMostQueued", std::to_string(tvEvents.size()));
    check(padEvents.size() == DriverFanout::kMostQueued, "and so does the port that hadn't polled", std::to_string(padEvents.size()));
    check(!padEvents.empty() && padEvents.back().json == "{\"n\":" + std::to_string(DriverFanout::kMostQueued + 4) + "}", "and the newest is last");
}

// A stopped GamePad page's port is closed: it keeps nothing, copies nothing, and an answer meant for
// it is dropped; the other port is unaffected.
void closedPort()
{
    CatalogDriver source;
    DriverFanout fanout(source, 2);
    C::Driver& tv = fanout.port(0);
    C::Driver& pad = fanout.port(1);
    C::CatalogRequest liked;
    liked.kind = "liked";
    uint32_t padAsked = pad.catalog(liked);
    source.pending.push_back({ "state", "{}" });
    tv.takeEvents();
    check(fanout.queued(1) == 1, "before the close the GamePad port holds what the TV page pulled", std::to_string(fanout.queued(1)));
    fanout.close(1);
    check(fanout.queued(1) == 0, "closing drops what the port queued", std::to_string(fanout.queued(1)));
    source.pending.push_back({ "state", "{}" });
    for (size_t i = 0; i < DriverFanout::kMostQueued + 5; ++i)
        source.pending.push_back({ "progress", "{}" });
    source.pending.push_back({ "catalog", "{\"id\":" + std::to_string(padAsked) + ",\"kind\":\"liked\"}" });
    auto tvEvents = tv.takeEvents();
    check(fanout.queued(1) == 0, "events stop being copied into the closed port", std::to_string(fanout.queued(1)));
    check(pad.takeEvents().empty(), "and a pull on it gives nothing");
    check(tvEvents.size() == DriverFanout::kMostQueued && tvEvents.back().type == "progress",
        "the TV page still gets its events", std::to_string(tvEvents.size()));
    check(types(tvEvents).find("catalog") == std::string::npos, "an answer meant for the closed port is dropped, not given to the TV page");
}

} // namespace

int main()
{
    theSwitch();
    addresses();
    routing();
    controls();
    touchMaps();
    sharedState();
    catalogAnswers();
    queueCap();
    closedPort();
    printf("%s\n", failures ? "screens-test: FAILED" : "screens-test: all passed");
    return failures ? 1 : 0;
}
