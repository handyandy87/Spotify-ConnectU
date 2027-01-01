// EngineThread.h's thread. Each loop, about 30 times a second, it takes the GamePad's presses and
// touches, runs the engine, ticks the driver, paints what changed of the page into the Screen's
// buffer and hands it over. With CONNECT_GAMEPAD_PAGE=1 a second page at 854x480 paints into the
// GamePad's overlay, on its own port of the same driver (ScreenPages.h, DriverFanout.h).

#include "EngineThread.h"

#include "AppName.h"
#include "AppRemotes.h"
#include "AppSounds.h"
#include "BiscottiBrowsing.h"
#include "BiscottiProfile.h"
#include "DriverFanout.h"
#include "EngineSupport.h"
#include "LoopPacing.h"
#include "ErrorPage.h"
#include "GamePadPage.h"
#include "Heartbeat.h"
#include "HomebrewCommunity.h"
#include "IdlePage.h"
#include "IdleScreen.h"
#include "Log.h"
#include "OutOfMemory.h"
#include "PageGestures.h"
#include "PageKeyboard.h"
#include "PageSounds.h"
#include "ScreenPages.h"
#include "TitleFiles.h"
#include "UiPage.h"

#include <coreinit/debug.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <vpad/input.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <wiiucompat.h>
#include <cstdint>
#include <vector>

namespace App {

namespace {

constexpr uint32_t kStackSize = 8 * 1024 * 1024;

// The app's page, packed into the content. Only it gets window.wiiu, which can forget the account.
const std::string kStartURL = std::string("file:///vol/content/") + kAppFolder + "/index.html";
const char* const kBridgeOrigin = "file://";
// What pages see as their user agent: the engine's own, then the console and the app after it.
const std::string kUserAgentSuffix = std::string(" (Nintendo WiiU; ") + kServiceName + ")";
// The fake phone pairs this long after the pairing screen comes up, with CONNECT_FAKE_PHONE=1.
constexpr double kFakePhoneDelayMs = 3000;
// A memory line this often.
constexpr double kMemoryPeriodMs = 10000;
constexpr double kPaintSummaryPeriodMs = 5000;

double nowMs()
{
    return OSTicksToMicroseconds(OSGetSystemTime()) / 1000.0;
}

// window.wiiu.community for the Settings page's Miiverse community row, on one view only.
// On unless HOMEBREW_COMMUNITY=0 in env.txt; off, the page has no window.wiiu.community.
void giveCommunity(Biscotti::View& view)
{
    if (!Present::flag("HOMEBREW_COMMUNITY", true))
        return;
    auto own = Present::ownTitle();
    std::string ids;
    view.setCommunity(Present::homebrewCommunityConfig(own.titleId, own.accessKey, &ids, Present::homebrewEnv, "connect"));
    logLine("community: the homebrew community on the revival there, %s", own.note.c_str());
    logLine("community: ids %s", ids.c_str());
}

// What shows in place of the app's page when it doesn't load. The page's own colors.
std::string errorPage(const std::string& url, const std::string& error)
{
    Present::ErrorPageOptions options;
    options.app = kAppTitle;
    options.address = url;
    options.reason = error;
    options.background = "#1b2419";
    options.text = "#ffffff";
    options.dim = "#bdbdbd";
    options.accent = "#648f00";
    return Present::errorPageHTML(options);
}

// The framework's default, less the buttons the player takes for itself: Plus plays and pauses, L and R
// skip, and ZL and ZR send MediaRewind and MediaFastForward, which the page takes as 15 seconds back
// and forward. X and Y keep the framework's ColorF0Red and ColorF1Green, the heart and Search. A stays
// Enter, which presses the focused control. The taken buttons still reach window.wiiu.gamepad.
Present::ControlsTable connectControls()
{
    using namespace Present::PadButton;
    using Present::ButtonRow;
    Present::GamePadControls controls;
    controls.overrideRows({
        ButtonRow { Plus, "Plus", { }, false },
        ButtonRow { L, "L", { }, false },
        ButtonRow { R, "R", { }, false },
        ButtonRow { ZL, "ZL", { "MediaRewind", 412 }, false },
        ButtonRow { ZR, "ZR", { "MediaFastForward", 417 }, false },
    });
    return controls.table();
}

class Session {
public:
    Session(Present::Screen& screen, Present::GamePadInput& input, Present::ForegroundEvents& foreground,
        AppDriver& driver, Clock& clock, ConsoleExecutor& executor, std::atomic<bool>& quitting, std::atomic<bool>& exitRequested)
        : m_screen(screen)
        , m_input(input)
        , m_foreground(foreground)
        , m_driver(driver)
        , m_clock(clock)
        , m_executor(executor)
        , m_quitting(quitting)
        , m_exitRequested(exitRequested)
        , m_width(screen.pageWidth())
        , m_height(screen.pageHeight())
    {
    }

    void run();

private:
    Biscotti::ViewClient viewClient(PageScreen screen);
    Biscotti::TabClient tabClient(PageScreen screen);
    void startGamePadPage(const Present::UiPageOptions& ui);
    void stopGamePadPage(const char* why);
    void loop();
    void applyInput();
    void applyEvent(const Present::GamePadEvent& event, PageScreen screen, bool fromRemote);
    Biscotti::View& viewOf(PageScreen screen);
    // The GamePad page is on the GamePad, so the GamePad's input goes to it.
    bool padUp() const { return m_padTab && m_padShown; }
    void applyForeground();
    void paint();
    uint64_t paintGamePad();
    void showError(const std::string& url, const std::string& error);

    Present::Screen& m_screen;
    Present::GamePadInput& m_input;
    Present::ForegroundEvents& m_foreground;
    AppDriver& m_driver;
    Clock& m_clock;
    ConsoleExecutor& m_executor;
    std::atomic<bool>& m_quitting;
    std::atomic<bool>& m_exitRequested;
    int m_width;
    int m_height;
    Biscotti::Tab* m_tab { nullptr };
    // window.wiiu.idle, over the screensaver main made. It outlives the Tab.
    Present::IdlePage m_idle { Present::IdleScreen::shared() };
    double m_startTime { 0 };
    double m_loadStart { 0 };
    bool m_firstLoad { true };
    double m_memoryLogged { 0 };
    bool m_phonePaired { false };
    std::vector<Present::GamePadEvent> m_events;
    // The remotes' buttons as GamePad events, kept apart while the GamePad page is up.
    std::vector<Present::GamePadEvent> m_remoteEvents;
    // Whether to skip the paint and sleep longer when nothing is going on, BISCOTTI_IDLE_SKIP.
    Present::LoopPacer m_pacer { false };
    // The app came to the front or went to the background since the last pass.
    bool m_foregroundMoved { false };
    // The stock UI sounds for taps, and window.wiiu.sound. Gone before shutdown, which stops the
    // audio.
    std::unique_ptr<Present::AppSounds> m_sounds;
    std::unique_ptr<Present::PageSounds> m_pageSounds;
    std::vector<Present::Rect> m_changed;
    const char* volatile m_profileStep { "start" };
    struct {
        double began { 0 };
        unsigned count { 0 };
        double totalMs { 0 };
        double maxMs { 0 };
        uint64_t tvPixels { 0 };
        uint64_t padPixels { 0 };
        unsigned slowLogs { 0 };
    } m_paintSummary;
    Present::GamePadPage m_pad { connectControls() };
    // The Wii Remotes and Pro Controllers main started: the pointer to the page, their buttons as
    // the GamePad's.
    Present::RemotesPage m_remotes;
    std::unique_ptr<Present::PageGestures<Biscotti::View>> m_gestures;
    // A load that failed, for the loop to put the error page up in its place. The error page is
    // up, for A and B and the page's own Try again.
    std::string m_failedURL;
    std::string m_failedError;
    Present::ErrorState m_error;
    // The page's address with the size and layout it is asked for.
    std::string m_startURL { kStartURL };
    // The page's text fields and the keyboard. After m_screen, which it holds.
    Present::PageKeyboard<Present::Screen, Biscotti::View, Biscotti::TextField> m_keyboard { m_screen, [](const std::string& line) { logLine("%s", line.c_str()); } };
    // The page whose field took focus last, which the keyboard serves.
    PageScreen m_keyboardScreen { PageScreen::TV };
    // The GamePad page, with CONNECT_GAMEPAD_PAGE=1 and the GamePad's overlay there. The fan-out
    // gives each page its own port on m_driver, port 0 the TV's and 1 the GamePad's. m_padTab's
    // GamePadPage takes the GamePad's buttons while it's up, and m_remotePad the remotes' for the
    // TV page.
    std::unique_ptr<DriverFanout> m_fanout;
    std::unique_ptr<Biscotti::Tab> m_padTab;
    Present::GamePadPage m_remotePad { connectControls() };
    // The GamePad page handed over its first paint, and the TV page came off the GamePad.
    bool m_padShown { false };
    // The GamePad page didn't load, so it goes at the next pass and the GamePad mirrors the TV again.
    bool m_padFailed { false };
};

void Session::run()
{
    m_startTime = nowMs();
    m_input.useSwitches();
    // A drag scrolls the page, and a tap clicks it then lets go of what it hovered.
    Present::PageGestures<Biscotti::View>::Options gestures;
    gestures.leaveAfterUp = true;
    gestures.log = [](const char* line) { logLine("%s", line); };
    gestures.logDrags = true;
    auto gestureSettings = Present::GestureSettings::fromEnvironment();
    // CONNECT_FLING=0: the first move past the slop isn't scrolled, as in the other apps.
    gestureSettings.keepFirstMove = Present::GestureSettings::on(getenv("CONNECT_FLING"));
    m_gestures = std::make_unique<Present::PageGestures<Biscotti::View>>(gestureSettings, OSTimerClockSpeed / 1000.0, gestures);
    mkdir((dataDir() + "/data").c_str(), 0700);
    Biscotti::initialize(dataDir() + "/data", "/vol/content/resources", [](const std::string& line) {
        logLine(LogLevel::Debug, "%s", line.c_str());
    });
    // The memory guard stopping the page's script loads the page again.
    Biscotti::setMemoryExhaustedHandler(Present::OutOfMemory::mark);
    logLine("engine up in %.0f ms", nowMs() - m_startTime);
    {
        Present::TitleFiles title;
        Present::StdioAssetFiles packed("/vol/content/");
        m_sounds = std::make_unique<Present::AppSounds>();
        m_sounds->load(title, packed, "connect", [](const std::string& line) { logLine("%s", line.c_str()); }, Present::AssetSource::Auto, true);
        m_pageSounds = std::make_unique<Present::PageSounds>(*m_sounds);
    }
    {
        // The page paints straight into the screen's page buffer, which the GPU reads.
        Biscotti::Tab tab(m_width, m_height, viewClient(PageScreen::TV), tabClient(PageScreen::TV), m_screen.pagePixels(), m_screen.pageStride());
        m_tab = &tab;
        tab.view().setIdle(&m_idle);
        Present::IdleScreen::setArtFetch(Biscotti::trustRootsFile(), Biscotti::defaultUserAgent() + kUserAgentSuffix);
        tab.view().setInput({ true, true, true });
        m_pad.attach(tab.view(), getenv, "connect");
        m_remotes.attach(tab.view(), "connect", Present::IdleScreen::shared());
        m_pad.onKeyDown([this](Biscotti::Key key, bool used) {
            if (m_pageSounds)
                m_pageSounds->key(key, used);
        });
        tab.view().setUserAgent(Biscotti::defaultUserAgent() + kUserAgentSuffix);
        // window.wiiu and window.wiiu.connect for the app's own page and no other.
        tab.view().setBridgeOrigins({ kBridgeOrigin });
        bool padPage = gamePadPageOn(getenv("CONNECT_GAMEPAD_PAGE"));
        if (padPage && !m_screen.overlayPixels(false)) {
            padPage = false;
            logLine(LogLevel::Error, "gamepad page: the GamePad has no overlay, so it shows the TV page fitted");
        }
        if (padPage)
            m_fanout = std::make_unique<DriverFanout>(m_driver, 2);
        tab.view().setConnect(m_fanout ? &m_fanout->port(0) : static_cast<Biscotti::Connect::Driver*>(&m_driver));
        // One view opens Miiverse: the GamePad page when there is one, this one otherwise.
        if (!padPage)
            giveCommunity(tab.view());
        if (m_sounds->on())
            tab.view().setSounds(m_pageSounds.get());
        logLine("bridge: window.wiiu.connect for %s pages", kBridgeOrigin);
        m_driver.start();
        auto ui = Present::readUiPageOptions(getenv, "CONNECT_UI_SCALE", "CONNECT_LAYOUT");
        if (!ui.note.empty())
            logLine("ui: %s", ui.note.c_str());
        logLine("ui: page scale %.2f, layout %s", ui.scale, padPage ? "tv on the TV, gamepad on the GamePad, CONNECT_GAMEPAD_PAGE=1" : ui.layout.empty() ? "auto" : ui.layout.c_str());
        m_startURL = screenPageURL(kStartURL, ui, padPage, PageScreen::TV);
        logLine("load: %s", m_startURL.c_str());
        tab.view().load(m_startURL);
        if (padPage)
            startGamePadPage(ui);
        loop();
        // Before the Tabs go, so no page asks the driver for anything after it.
        stopGamePadPage(nullptr);
        tab.view().setConnect(nullptr);
        m_tab = nullptr;
    }
    m_pageSounds.reset();
    m_sounds.reset();
    Biscotti::shutdown();
}

Biscotti::ViewClient Session::viewClient(PageScreen screen)
{
    Biscotti::ViewClient client;
    // The GamePad page's loads only go in the log; the error page and its Try again are the TV page's.
    if (screen == PageScreen::GamePad) {
        client.loadFinished = [] { logLine("gamepad page: loaded"); };
        client.loadFailed = [](const std::string& url, const std::string& error) {
            logLine(LogLevel::Error, "gamepad page: failed %s: %s", url.c_str(), error.c_str());
        };
        client.exitRequested = [this] {
            if (!m_exitRequested.exchange(true))
                logLine("exit: the GamePad page asked to leave, back to the Wii U Menu");
        };
        client.textFieldFocused = [this](const Biscotti::TextField& field) {
            m_keyboardScreen = PageScreen::GamePad;
            m_keyboard.focused(field);
        };
        client.textFieldTapped = [this](const Biscotti::TextField& field) {
            m_keyboardScreen = PageScreen::GamePad;
            m_keyboard.tapped(field);
        };
        client.textFieldBlurred = [this] {
            if (m_keyboardScreen == PageScreen::GamePad)
                m_keyboard.blurred();
        };
        return client;
    }
    client.loadStarted = [this] {
        m_loadStart = nowMs();
        if (m_error.loadStarted())
            logLine("error: Try again from the page, loading");
    };
    client.loadFinished = [this] {
        logLine("load: finished in %.0f ms%s", nowMs() - m_loadStart, m_firstLoad ? ", the first since start" : "");
        if (m_firstLoad)
            logLine("load: page up %.0f ms after start", nowMs() - m_startTime);
        m_firstLoad = false;
    };
    client.loadFailed = [](const std::string& url, const std::string& error) {
        logLine(LogLevel::Error, "load: failed %s: %s", url.c_str(), error.c_str());
    };
    // The page's window.wiiu.exit(). The main thread asks ProcUI for the Menu, and the loop ends
    // when ProcUI says so.
    client.exitRequested = [this] {
        if (!m_exitRequested.exchange(true))
            logLine("exit: the page asked to leave, back to the Wii U Menu");
    };
    // What's in a field stays out of the log, since it can be a search or a password.
    client.textFieldFocused = [this](const Biscotti::TextField& field) {
        m_keyboardScreen = PageScreen::TV;
        m_keyboard.focused(field);
    };
    // A tap on the field that kept focus after its keyboard closed. A tap while one is up does nothing.
    client.textFieldTapped = [this](const Biscotti::TextField& field) {
        m_keyboardScreen = PageScreen::TV;
        m_keyboard.tapped(field);
    };
    client.textFieldBlurred = [this] {
        if (m_keyboardScreen == PageScreen::TV)
            m_keyboard.blurred();
    };
    return client;
}

Biscotti::TabClient Session::tabClient(PageScreen screen)
{
    Biscotti::TabClient client;
    if (screen == PageScreen::GamePad) {
        client.pageFailed = [this](const std::string& url, const std::string& error, int) {
            logLine(LogLevel::Error, "gamepad page: %s didn't load: %s", url.c_str(), error.c_str());
            m_padFailed = true;
        };
        client.newWindow = [](const std::string& url) -> Biscotti::Tab* {
            logLine("load: no window for %s", url.c_str());
            return nullptr;
        };
        return client;
    }
    // The error page loads from the loop, once the failed load is done with.
    client.pageFailed = [this](const std::string& url, const std::string& error, int) {
        logLine(LogLevel::Error, "load: %s didn't load: %s", url.c_str(), error.c_str());
        m_failedURL = url;
        m_failedError = error;
    };
    // The app is one page, so a page that opens a window gets none.
    client.newWindow = [](const std::string& url) -> Biscotti::Tab* {
        logLine("load: no window for %s", url.c_str());
        return nullptr;
    };
    return client;
}

// The GamePad page: the same page at the GamePad's size, painting into its overlay, on port 1. Until
// its first paint the GamePad keeps showing the TV page fitted. It gets no window.wiiu.idle, so the
// screensaver card stays the TV page's, and no remotes.
void Session::startGamePadPage(const Present::UiPageOptions& ui)
{
    m_padTab = std::make_unique<Biscotti::Tab>(kGamePadPageWidth, kGamePadPageHeight, viewClient(PageScreen::GamePad),
        tabClient(PageScreen::GamePad), m_screen.overlayPixels(false), m_screen.overlayStride(false));
    auto& view = m_padTab->view();
    view.setInput({ true, true, true });
    m_remotePad.attach(m_tab->view(), getenv, "connect tv");
    m_pad.attach(view, getenv, "connect");
    m_remotePad.onKeyDown([this](Biscotti::Key key, bool used) {
        if (m_pageSounds)
            m_pageSounds->key(key, used);
    });
    view.setUserAgent(Biscotti::defaultUserAgent() + kUserAgentSuffix);
    view.setBridgeOrigins({ kBridgeOrigin });
    view.setConnect(&m_fanout->port(1));
    giveCommunity(view);
    if (m_sounds->on())
        view.setSounds(m_pageSounds.get());
    std::string url = screenPageURL(kStartURL, ui, true, PageScreen::GamePad);
    logLine("gamepad page: %dx%d into the GamePad's overlay, load %s", kGamePadPageWidth, kGamePadPageHeight, url.c_str());
    view.load(url);
}

// Takes the GamePad page away and gives the GamePad the TV page again, its buttons included. why
// goes in the log, nullptr at the app's end.
void Session::stopGamePadPage(const char* why)
{
    if (!m_padTab)
        return;
    m_padTab->view().setConnect(nullptr);
    m_padTab.reset();
    m_fanout->close(1);
    if (!why)
        return;
    // The overlay goes see-through, so the TV page shows under it as before.
    m_screen.lockOverlay(false);
    uint32_t* pixels = m_screen.overlayPixels(false);
    int stride = m_screen.overlayStride(false);
    for (int y = 0; y < kGamePadPageHeight; ++y)
        memset(reinterpret_cast<uint8_t*>(pixels) + y * stride, 0, kGamePadPageWidth * 4);
    m_screen.unlockOverlay(false, { 0, 0, kGamePadPageWidth, kGamePadPageHeight });
    m_screen.setPageRect(false, Present::kWholeScreen);
    m_padShown = false;
    if (m_keyboardScreen == PageScreen::GamePad) {
        m_keyboard.blurred();
        m_keyboardScreen = PageScreen::TV;
    }
    m_pad.attach(m_tab->view(), getenv, "connect");
    logLine(LogLevel::Error, "gamepad page: off, %s; the GamePad shows the TV page fitted", why);
}

Biscotti::View& Session::viewOf(PageScreen screen)
{
    return screen == PageScreen::GamePad && padUp() ? m_padTab->view() : m_tab->view();
}

void Session::loop()
{
    auto backend = Biscotti::ProfileBackend::console();
    backend.milliseconds = nowMs;
    backend.log = [](const std::string& line) { logLine("%s", line.c_str()); };
    Biscotti::ProfileSession profile(dataDir(), std::move(backend));
    profile.begin(&m_profileStep);
    uint32_t profileFrames = 0;
    m_memoryLogged = nowMs();
    // A pass that takes longer than HEARTBEAT_ENGINE_STALL_MS gets a record in log.txt.
    Present::Heartbeat::Pulse pulse = Present::Heartbeat::watch("Engine", Present::Heartbeat::engineStallMs());
    // The keyboard's lines to log.txt, and the ones around each swkbd call written out at once.
    m_screen.setKeyboardLog([](const std::string& line) { logLine("%s", line.c_str()); });
    m_screen.setKeyboardTrace([](const std::string& line) { wiiu_diag_now(WIIU_LOG_INFO, line.data(), line.size()); });
    m_pacer = Present::LoopPacer(Present::flag("BISCOTTI_IDLE_SKIP", false));
    if (m_pacer.enabled())
        logLine("loop: BISCOTTI_IDLE_SKIP=1, a still page skips the paint and sleeps up to %d ms", Present::kIdleSleepMs);
    while (!m_quitting) {
        pulse.beat();
        double frameStart = nowMs();
        uint32_t profileStart = profile.ticks();
        m_profileStep = "input";
        applyForeground();
        applyInput();
        m_profileStep = "jobs";
        m_executor.runEngineJobs();
        // The fake phone pairs a moment after the pairing screen is up, when env.txt asks for it.
        if (!m_phonePaired && Present::flag("CONNECT_FAKE_PHONE", false) && frameStart - m_startTime >= kFakePhoneDelayMs) {
            m_phonePaired = true;
            logLine("fake phone: paired, CONNECT_FAKE_PHONE=1");
            m_driver.simulatePhonePaired();
        }
        m_profileStep = "driver";
        m_driver.tick(m_clock.monotonicMs());
        m_keyboard.frame(viewOf(m_keyboardScreen));
        m_error.frame();
        m_profileStep = "iterate";
        Biscotti::iterate();
        m_profileStep = "page";
        if (m_padFailed) {
            m_padFailed = false;
            stopGamePadPage("its page didn't load");
        }
        if (Present::OutOfMemory::take("the page loads again")) {
            m_tab->view().load(m_startURL);
            m_driver.pageReloaded();
            // The GamePad page goes too, which gives the memory it held back.
            stopGamePadPage("the memory guard stopped a page");
        }
        m_idle.poll(m_tab->view());
        if (!m_failedURL.empty())
            showError(std::exchange(m_failedURL, { }), std::exchange(m_failedError, { }));
        Present::LoopPass pass;
        pass.input = !m_events.empty();
        pass.pageWantsFrame = m_tab->view().wantsFrame() || (m_padTab && m_padTab->view().wantsFrame());
        pass.appBusy = m_foregroundMoved || m_keyboard.fieldFocused() || m_gestures->layer().active();
        pass.floorMs = m_gestures->loopFloorMs();
        m_foregroundMoved = false;
        Present::LoopPlan plan = m_pacer.next(pass, frameStart);
        std::string modeLine = m_pacer.takeLine();
        if (!modeLine.empty())
            logLine("%s", modeLine.c_str());
        if (plan.paint)
            paint();
        if (frameStart - m_memoryLogged >= kMemoryPeriodMs) {
            m_memoryLogged = frameStart;
            logLine(LogLevel::Debug, "memory: malloc in use %u KiB of %u KiB", static_cast<unsigned>(wiiu_malloc_in_use()) / 1024,
                static_cast<unsigned>(wiiu_malloc_arena()) / 1024);
        }
        // A profile frame covers the loop pass before its pacing sleep.
        profile.frame(++profileFrames, profileStart);
        m_profileStep = "sleep";
        // About 30 times a second, 60 while a finger is down or the page glides, and the rest of
        // the time goes to the main thread's frames. With BISCOTTI_IDLE_SKIP=1 a still page sleeps
        // up to 100 ms instead, in slices that a GamePad event or an engine job cuts short.
        int sleepMs = Present::sleepLeft(plan.sleepMs, nowMs() - frameStart);
        auto sleepFor = [](int ms) { OSSleepTicks(OSMillisecondsToTicks(ms)); };
        if (plan.paint)
            sleepFor(sleepMs);
        else
            Present::sleepUntilInput(sleepMs, [this] { return m_input.pending() || m_executor.hasEngineJobs(); }, sleepFor);
    }
    profile.finish();
    Present::Heartbeat::remove();
}

// What the GamePad did since the last loop, in order, as the main thread read it at every frame.
// A touch clicks the page; A plays or pauses, L and R go back and forward. Each goes to the
// driver as the page's own command would. With the GamePad page up, the GamePad's own input goes
// to it and the remotes' to the TV page; otherwise it all goes to the one page.
void Session::applyInput()
{
    m_events.clear();
    m_remoteEvents.clear();
    m_input.take(m_events);
    // A text field focused from here to the end is the user's doing, PageKeyboard.h.
    m_keyboard.inputStarts();
    bool padOn = padUp();
    // The remotes' pointer goes to the TV page here, and their buttons come after the GamePad's.
    m_remotes.apply(m_tab->view(), m_width, m_height, padOn ? m_remoteEvents : m_events);
    for (auto& event : m_events)
        applyEvent(event, inputPage(padOn, false), false);
    for (auto& event : m_remoteEvents)
        applyEvent(event, inputPage(padOn, true), true);
    auto& padView = viewOf(inputPage(padOn, false));
    (usesTvControls(m_padTab != nullptr, padOn, false) ? m_remotePad : m_pad).sticks(padView, m_input, nowMs());
    // A hold, and the glide after a drag.
    m_gestures->step(padView, OSGetSystemTime());
    auto pressed = [](const Present::GamePadEvent& event) {
        return event.kind == Present::GamePadEvent::Kind::TouchDown || event.kind == Present::GamePadEvent::Kind::Press;
    };
    m_keyboard.inputEnds(std::any_of(m_events.begin(), m_events.end(), pressed) || std::any_of(m_remoteEvents.begin(), m_remoteEvents.end(), pressed));
}

void Session::applyEvent(const Present::GamePadEvent& event, PageScreen screen, bool fromRemote)
{
    using Kind = Present::GamePadEvent::Kind;
    using Command = Biscotti::Connect::Command;
    auto& view = viewOf(screen);
    auto send = [this](Command command, double number = 0) {
        Biscotti::Connect::CommandRequest request;
        request.command = command;
        request.number = number;
        m_driver.command(request);
    };
    // The GamePad page fills the GamePad's screen at its own size; the TV page sits where the last
    // frame fitted it on the GamePad, or whole for the remotes.
    TouchMap map = touchMap(padUp(), fromRemote);
    bool onPadPage = map == TouchMap::GamePadPage;
    int width = onPadPage ? kGamePadPageWidth : m_width;
    int height = onPadPage ? kGamePadPageHeight : m_height;
    Present::Rect shown = onPadPage ? Present::Rect { 0, 0, kGamePadPageWidth, kGamePadPageHeight }
        : map == TouchMap::WholeTVPage ? Present::Rect { 0, 0, m_width, m_height } : m_screen.pageRect(false);
    if (event.kind == Kind::TouchDown || event.kind == Kind::TouchMove || event.kind == Kind::TouchUp) {
        // The sound's hit test goes first, so it sees the page the finger landed on.
        if (shown.width && shown.height) {
            int x = std::clamp((event.x - shown.x) * width / shown.width, 0, width - 1);
            int y = std::clamp((event.y - shown.y) * height / shown.height, 0, height - 1);
            if (event.kind == Kind::TouchDown)
                m_pageSounds->touchDown(view, x, y);
            else if (event.kind == Kind::TouchMove)
                m_pageSounds->touchMove(view, x, y);
            else
                m_pageSounds->touchUp(view, x, y);
        }
    }
    if (m_gestures->apply(event, view, shown, width, height))
        return;
    if (event.kind == Kind::Press && event.button == VPAD_BUTTON_A) {
        if (m_error.active()) {
            m_error.retry();
            logLine("error: A, trying again");
            m_tab->view().load(m_startURL);
            return;
        }
        // A on the text field that has focus brings the keyboard back.
        if (screen == m_keyboardScreen && m_keyboard.pressA(view))
            return;
    }
    // B has nothing to go back to here, and only HOME or the Leave button leaves.
    if (event.kind == Kind::Press && event.button == VPAD_BUTTON_B && m_error.active())
        return;
    // The remotes' buttons on the TV page go through their own controls while the GamePad page has
    // the GamePad's, and so does the GamePad's input until that page has painted.
    (usesTvControls(m_padTab != nullptr, padUp(), fromRemote) ? m_remotePad : m_pad).button(view, event);
    if (event.kind != Kind::Press)
        return;
    switch (event.button) {
    case VPAD_BUTTON_PLUS: {
        std::string playback = m_driver.playbackState();
        send(playback == "playing" || playback == "buffering" ? Command::Pause : Command::Play);
        break;
    }
    case VPAD_BUTTON_L:
        send(Command::Previous);
        break;
    case VPAD_BUTTON_R:
        send(Command::Next);
        break;
    default:
        break;
    }
}

// HOME coming up and going away, as the main thread's ProcUI callbacks queued them. The page is
// marked hidden and visible, which fires visibilitychange and window.wiiu's event.
void Session::applyForeground()
{
    while (auto foreground = m_foreground.take()) {
        logLine("foreground: %s", *foreground ? "acquired" : "released");
        m_tab->setVisible(*foreground);
        if (m_padTab)
            m_padTab->setVisible(*foreground);
        m_foregroundMoved = true;
    }
}

void Session::showError(const std::string& url, const std::string& error)
{
    m_error.show();
    m_tab->view().loadErrorPage(errorPage(url, error), url);
}

void Session::paint()
{
    double began = nowMs();
    m_profileStep = "paint-tv";
    auto& view = m_tab->view();
    // The main thread's frames skip copying the page while it's locked, and show the last one.
    m_screen.lockPage();
    m_changed.clear();
    uint64_t tvPixels = 0;
    view.paint([this, &tvPixels](const uint32_t*, int, int x, int y, int width, int height) {
        tvPixels += static_cast<uint64_t>(width) * height;
        m_changed.push_back({ x, y, width, height });
    });
    m_screen.unlockPage(m_changed, nullptr, 0);
    uint64_t padPixels = m_padTab ? paintGamePad() : 0;
    double ended = nowMs();
    double elapsed = ended - began;
    auto& summary = m_paintSummary;
    if (!summary.count)
        summary.began = began;
    ++summary.count;
    summary.totalMs += elapsed;
    summary.maxMs = std::max(summary.maxMs, elapsed);
    summary.tvPixels += tvPixels;
    summary.padPixels += padPixels;
    if (elapsed >= 150 && summary.slowLogs < 3) {
        ++summary.slowLogs;
        logLine("page paint: %.0f ms, TV damage %llu px, GamePad page damage %llu px, includes rendering update, layout and buffer handoff", elapsed,
            static_cast<unsigned long long>(tvPixels), static_cast<unsigned long long>(padPixels));
    }
    if (ended - summary.began >= kPaintSummaryPeriodMs) {
        // I keep quiet when the page has no damage and no slow paints.
        if (summary.tvPixels || summary.padPixels || summary.maxMs >= 150)
            logLine("page paint: summary: %u paints, max %.0f ms, mean %.1f ms, TV damage %llu px, GamePad page damage %llu px", summary.count,
                summary.maxMs, summary.totalMs / summary.count, static_cast<unsigned long long>(summary.tvPixels), static_cast<unsigned long long>(summary.padPixels));
        summary = { };
    }
    m_profileStep = "page";
}

// The GamePad page into the GamePad's overlay. The first paint it hands over takes the TV page off
// the GamePad, from the same frame on.
uint64_t Session::paintGamePad()
{
    m_profileStep = "paint-gamepad";
    m_screen.lockOverlay(false);
    uint64_t pixels = 0;
    int left = kGamePadPageWidth, top = kGamePadPageHeight, right = 0, bottom = 0;
    m_padTab->view().paint([&](const uint32_t*, int, int x, int y, int width, int height) {
        pixels += static_cast<uint64_t>(width) * height;
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x + width);
        bottom = std::max(bottom, y + height);
    });
    bool painted = left < right && top < bottom;
    m_screen.unlockOverlay(false, painted ? Present::Rect { left, top, right - left, bottom - top } : Present::Rect { });
    if (painted && !m_padShown) {
        m_padShown = true;
        m_screen.setPageRect(false, { });
        logLine("gamepad page: first paint up, the TV page is off the GamePad");
    }
    return pixels;
}

} // namespace

EngineThread::EngineThread(Present::Screen& screen, Present::GamePadInput& input, Present::ForegroundEvents& foreground,
    AppDriver& driver, Clock& clock, ConsoleExecutor& executor, const Config& config)
    : m_screen(screen)
    , m_input(input)
    , m_foreground(foreground)
    , m_driver(driver)
    , m_clock(clock)
    , m_executor(executor)
    , m_config(config)
{
}

EngineThread::~EngineThread()
{
    stop();
    free(m_stack);
}

bool EngineThread::start()
{
    m_stack = memalign(16, kStackSize);
    if (!m_stack)
        return false;
    // An 8 MiB stack, since layout and script go deeper than the main thread's stack allows, and a
    // step under the main thread on its core. Core 1 and 17 in the placement table's ENGINE row.
    int core = 1, priority = 17;
    wiiu_thread_place("ENGINE", &core, &priority);
    m_started = OSCreateThread(&m_thread, threadMain, 0, reinterpret_cast<char*>(this), static_cast<uint8_t*>(m_stack) + kStackSize,
        kStackSize, priority, static_cast<OSThreadAttributes>(wiiu_thread_affinity(core)));
    if (!m_started)
        return false;
    OSSetThreadName(&m_thread, "engine");
    OSResumeThread(&m_thread);
    return true;
}

// The exit's wait for window.wiiu.community's threads.
constexpr unsigned kCommunityStopMs = 1500;

void EngineThread::stop()
{
    if (!m_started)
        return;
    // Community posts stop first, so none is in the library while the page goes.
    OSTime start = OSGetSystemTime();
    bool ended = Biscotti::stopCommunity(kCommunityStopMs);
    logLine("exit: community threads %s in %u ms", ended ? "ended" : "still in the library, left to the process's end",
        static_cast<unsigned>(OSTicksToMilliseconds(OSGetSystemTime() - start)));
    m_quitting = true;
    OSJoinThread(&m_thread, nullptr);
    m_started = false;
}

int EngineThread::threadMain(int, const char** argv)
{
    // argv is the EngineThread that start() handed OSCreateThread.
    auto* thread = static_cast<EngineThread*>(const_cast<void*>(static_cast<const void*>(argv)));
    Session session(thread->m_screen, thread->m_input, thread->m_foreground, thread->m_driver, thread->m_clock,
        thread->m_executor, thread->m_quitting, thread->m_exitRequested);
    session.run();
    return 0;
}

} // namespace App
