// The app, a Wii U Connect receiver on the engine in ../webkit. The main thread runs ProcUI's loop
// and puts a frame up on both screens every vsync, and EngineThread.cpp's thread does everything
// else. The player decodes and plays through AudioPlayer; FakeDriver and FakePlayer stand in only
// when CONNECT_FAKE_PHONE or CONNECT_PLAYER=0 asks for them.

#include "AppName.h"
#include "ClientId.h"
#include "Config.h"
#include "EngineThread.h"
#include "FakeDriver.h"
#include "AudioPlayer.h"
#include "BootImage.h"
#include "FakePlayer.h"
#include "FileStorage.h"
#include "Foreground.h"
#include "AppRemotes.h"
#include "BiscottiApp.h"
#include "GamePadInput.h"
#include "IdleDriver.h"
#include "IdleScreen.h"
#include "Log.h"
#include "Screen.h"
#include "ScreenPages.h"
#include "ServerClock.h"
#include "StartNotice.h"
#include "SessionDriver.h"
#include "StorageSave.h"
#include "console/ConsoleClock.h"
#include "console/ConsoleAudioSink.h"
#include "console/ConsoleExecutor.h"
#include "console/ConsoleHttp.h"
#include "console/ConsoleNet.h"
#include "console/ConsoleRandom.h"
#include "console/ConsoleTls.h"
#include "Heartbeat.h"
#include "wiiucompat.h"

#include <coreinit/debug.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <curl/curl.h>
#include <nn/ac/ac_c.h>
#include <proc_ui/procui.h>
#include <sysapp/launch.h>
#include <whb/proc.h>
#include <wiiucompat.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

// What the settings view starts with: the config's values, the names env.txt locks, and whether
// UI_SOUNDS=1 forces the sounds on.
Biscotti::Connect::Settings settingsOf(const App::Config& config)
{
    Biscotti::Connect::Settings settings;
    settings.quality = config.bitrate;
    settings.normalize = config.normalize;
    settings.lyrics = config.lyrics;
    settings.gamePad = config.gamePadPage;
    const char* sounds = getenv("UI_SOUNDS");
    settings.soundsForced = sounds && !strcmp(sounds, "1");
    settings.locked = config.locked;
    settings.kept = config.settingsKept;
    settings.lyricLeadMs = config.lyricLeadMs;
    return settings;
}

// ProcUI's release and acquire for the HOME menu, queued for the engine thread, which hands them to
// the page. The callbacks run on ProcUI's thread while the main thread waits in WHBProcIsRunning.
Present::ForegroundEvents foregroundEvents;

uint32_t released(void*)
{
    // The engine thread's save of the cookie jar and web storage, waited on with a bound, before the
    // page hears of HOME. The writer runs it at its next pass.
    if (unsigned ms = Biscotti::appSaveMs(getenv("BISCOTTI_APP_SAVE_MS"))) {
        uint64_t start = OSTicksToMilliseconds(OSGetSystemTime());
        auto result = Biscotti::storageSaveRequests().requestWithin(ms,
            [] { return static_cast<uint64_t>(OSTicksToMilliseconds(OSGetSystemTime())); },
            [] { OSSleepTicks(OSMillisecondsToTicks(1)); });
        std::string line = Biscotti::storageSaveLine(result, OSTicksToMilliseconds(OSGetSystemTime()) - start);
        OSReport("%s\n", line.c_str());
    }
    foregroundEvents.released();
    return 0;
}

uint32_t acquired(void*)
{
    foregroundEvents.acquired();
    return 0;
}

// env.txt: every line goes in the environment, for the engine's switches and this app's, and the
// app's own are read into a Config.
App::Config readEnvironment(App::Storage& storage)
{
    std::string text;
    if (!storage.read("env.txt", text)) {
        App::Config config;
        std::string saved;
        if (storage.read("settings.txt", saved))
            App::applySavedSettings(config, saved);
        return config;
    }
    wiiu_env_apply(text.data(), text.size());
    std::vector<std::string> problems;
    auto config = App::parseConfig(text, &problems);
    for (auto& problem : problems)
        App::logLine(App::LogLevel::Error, "env.txt: %s", problem.c_str());
    std::string saved;
    if (config.keepSettings && storage.read("settings.txt", saved)) {
        App::applySavedSettings(config, saved);
        App::logLine("settings.txt: quality %d, loudness %s, lyrics %s, display mode %s", config.bitrate, config.normalize ? "on" : "off", config.lyrics ? "on" : "off",
            config.gamePadPage ? "GamePad Optimized" : "Mirrored");
    }
    return config;
}

std::string addressText();

// The app's network connection and the console's address as a dotted quad, for the pairing's A
// record.
std::string connectNetwork()
{
    BOOL connected = FALSE;
    ACIsApplicationConnected(&connected);
    if (!connected) {
        NNResult result = ACConnect();
        if (NNResult_IsFailure(result))
            App::logLine(App::LogLevel::Error, "ACConnect failed with %08x", static_cast<unsigned>(result.value));
    }
    return addressText();
}

// The address the network has now, 0.0.0.0 when there is none.
std::string addressText()
{
    uint32_t address = 0;
    ACGetAssignedAddress(&address);
    char text[16];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", static_cast<unsigned>(address >> 24), static_cast<unsigned>((address >> 16) & 255),
        static_cast<unsigned>((address >> 8) & 255), static_cast<unsigned>(address & 255));
    return text;
}

// An engine part's start, from the main thread with the screen up and no Biscotti::App to ask: true when
// it worked. When it didn't, or BISCOTTI_APP_FORCE_START_FAIL=1, the reason is on both screens for about
// 10 s and false comes back, and the caller takes the app to the Menu.
bool startedOrShown(Present::Screen& screen, bool started, const char* reason)
{
    Biscotti::AppPlatform platform;
    platform.running = [] { return WHBProcIsRunning() != 0; };
    platform.milliseconds = [] { return static_cast<uint64_t>(OSTicksToMilliseconds(OSGetSystemTime())); };
    platform.sleepMs = [](unsigned ms) { OSSleepTicks(OSMillisecondsToTicks(ms)); };
    platform.getenv = [](const char* name) { return ::getenv(name); };
    platform.log = [](const std::string& line) { App::logLine("%s", line.c_str()); };
    return Biscotti::checkStart(started, Present::startFailure(screen, reason), platform);
}

} // namespace

int main(int, char**)
{
    WHBProcInit();
    // ProcUI can't give a callback back, so these stay for the process.
    ProcUIRegisterCallback(PROCUI_CALLBACK_RELEASE, released, nullptr, 100);
    ProcUIRegisterCallback(PROCUI_CALLBACK_ACQUIRE, acquired, nullptr, 100);
    wiiu_diag_set_level(WIIU_LOG_WARN);
    wiiu_diag_set_max_kb(1024);
    App::openLog();
    App::logLine("%s starting", App::kAppName);
    App::FileStorage storage(App::dataDir());
    unsigned removed = storage.recoverAndPurgeReplacements();
    App::Config config = readEnvironment(storage);
    wiiu_diag_line(removed ? WIIU_LOG_WARN : WIIU_LOG_INFO, "storage: removed %u abandoned replacement files", removed);
    App::setLogLevel(config.logLevel);
    // A fault on any thread writes its registers and stack to log.txt, and a main or engine loop that
    // stops gets a record there from the heartbeat's threads.
    wiiu_crash_context_start();
    Present::Heartbeat::startStallOnly();
    App::logLine("persistent login %s, %d kbit/s, %d s in memory, log %s", 
        config.persist ? "on" : "off, CONNECT_PERSISTENT_LOGIN=0", config.bitrate, config.memoryBufferSeconds, App::logLevelName(config.logLevel));
    App::logLine("dealer %s, gzip pushes %s", config.dealer ? "on" : "off, CONNECT_DEALER=0", config.gzipPushes ? "on" : "off, CONNECT_GZIP_PUSHES=0");
    App::logLine("update_context %s", config.updateContext ? "merged" : "ignored, CONNECT_UPDATE_CONTEXT=0");
    App::logLine("lyrics %s", config.lyrics ? "on" : "off, CONNECT_LYRICS=0");
    App::logLine("lyric lead %d ms%s", config.lyricLeadMs, config.lyricLeadMs != 500 ? ", LYRIC_LEAD_MS" : "");
    App::logLine("video %s", config.video ? "on, CONNECT_VIDEO=1" : "off");
    if (config.video)
        App::logLine("video opens %s", config.videoFullscreen ? "full screen" : "windowed, CONNECT_VIDEO_FULLSCREEN=0");
    App::logLine("video shape %s", config.videoShape ? "on, CONNECT_VIDEO_SHAPE=1: structure and key names only, no values" : "off");
    App::logLine("video types %s", config.videoTypes ? "on, CONNECT_VIDEO_TYPES=1: announces video/episode and video/track, which the app can't play" : "off");
    if (!config.locked.empty()) {
        std::string names;
        for (auto& name : config.locked)
            names += (names.empty() ? "" : ", ") + name;
        App::logLine("settings: env.txt sets %s, so the settings view leaves %s alone", names.c_str(), config.locked.size() == 1 ? "it" : "them");
    }
    App::logLine("web api parts %s", config.webApi ? "on, CONNECT_WEBAPI=1" : "off");
    App::logLine("pairing code %s", config.pairCode ? "on" : "off, CONNECT_PAIR_CODE=0");
    App::logLine("server time %s", config.serverTime ? "on" : "off, CONNECT_SERVER_TIME=0 reports the console's own clock");
    App::logLine("catalog thread %s", config.catalogThread ? "on" : "off, CONNECT_CATALOG_THREAD=0");

    // The page fills the TV, and the GamePad shows the same picture fitted to its 854x480. With
    // CONNECT_GAMEPAD_PAGE=1 the GamePad also gets an overlay for the GamePad page to paint, and
    // shows the TV page until it has. A screen that won't start with it starts without.
    // The engine thread reads its switch from the environment, so the settled value goes there.
    bool gamePadPage = config.gamePadPage;
    setenv("CONNECT_GAMEPAD_PAGE", gamePadPage ? "1" : "0", 1);
    App::logLine("display mode: %s", gamePadPage ? "GamePad Optimized" : "Mirrored");
    Present::Layout tv { Present::kWholeScreen, false };
    Present::Layout gamePad { Present::kWholeScreen, gamePadPage };
    auto screen = std::make_unique<Present::Screen>(tv, gamePad);
    bool started = screen->start();
    if (!started && gamePadPage) {
        App::logLine(App::LogLevel::Error, "gamepad page: no screen with the GamePad's overlay (%s), starting without it", screen->error());
        screen.reset();
        gamePad.overlay = false;
        screen = std::make_unique<Present::Screen>(tv, gamePad);
        started = screen->start();
    } else if (gamePadPage)
        App::logLine("gamepad page: on");
    if (!started) {
        App::logLine(App::LogLevel::Error, "no screen: %s", screen->error());
        // With nothing to show anything on, it's back to the menu.
        SYSLaunchMenu();
        while (WHBProcIsRunning())
            OSSleepTicks(OSMillisecondsToTicks(16));
        screen.reset();
        Present::Heartbeat::stop();
        App::closeLog();
        WHBProcShutdown();
        return 0;
    }
    // The wuhb's boot pictures as the first frame, before anything else starts.
    Present::showBootPictures(*screen);
    App::logLine("TV %dx%d through GX2", screen->pageWidth(), screen->pageHeight());

    {
        App::ConsoleClock consoleClock;
        App::ServerClock serverClock;
        serverClock.setLog([](const std::string& line) { App::logLine("%s", line.c_str()); });
        App::CorrectedClock clock(consoleClock, serverClock, config.serverTime);
        {
            int64_t seconds = static_cast<int64_t>(clock.unixMs() / 1000);
            App::logLine("clock: unix time year %d, %s", static_cast<int>(App::unixYear(seconds)),
                seconds >= App::kTrustedClockFloor ? "release dates checked" : "before 2020, release dates not checked");
        }
        App::ConsoleExecutor executor;
        if (!startedOrShown(*screen, executor.start(), "the worker threads didn't start")) {
            SYSLaunchMenu();
            while (WHBProcIsRunning())
                OSSleepTicks(OSMillisecondsToTicks(16));
            Present::Heartbeat::stop();
            screen.reset();
            App::closeLog();
            WHBProcShutdown();
            return 0;
        }
        // The real driver signs in to the service; CONNECT_FAKE_PHONE=1 picks the fake one, which
        // plays made-up tracks for the page.
        const char* fakePhone = getenv("CONNECT_FAKE_PHONE");
        bool useFake = fakePhone && !strcmp(fakePhone, "1");
        curl_global_init(CURL_GLOBAL_DEFAULT);
        App::FakeDriver fakeDriver(App::kDeviceName, &storage);
        fakeDriver.setSettings(settingsOf(config));
        App::ConsoleRandom random;
        App::ConsoleUdpSocket udp;
        App::ConsoleTcpListener listener;
        App::ConsoleTcpConnector connector;
        connector.log = [](const std::string& line) { App::logLine("%s", line.c_str()); };
        std::atomic<bool> networkClosing { false };
        App::ConsoleHttpClient consoleHttp;
        App::ConsoleHttpClient consoleCatalogHttp;
        App::TimedHttpClient http(consoleHttp, consoleClock, serverClock);
        App::TimedHttpClient catalogHttp(consoleCatalogHttp, consoleClock, serverClock);
        App::ConsoleTlsConnector tls;
        // The real player, or with CONNECT_PLAYER=0 one that only counts the clock.
        App::FakePlayer fakePlayer(clock);
        App::ConsoleHttpClient cdn(true);
        App::ConsoleAudioSink sink;
        App::AudioPlayerOptions playerOptions;
        playerOptions.bitrate = config.bitrate;
        playerOptions.bufferSeconds = config.memoryBufferSeconds;
        playerOptions.startLeadMs = config.startLeadMs;
        playerOptions.normalize = config.normalize;
        playerOptions.trace = config.audioTrace;
        App::AudioPlayer audioPlayer({ cdn, clock, sink }, playerOptions,
            [](const std::string& line) { App::logLine("%s", line.c_str()); });
        App::Player& player = config.realPlayer ? static_cast<App::Player&>(audioPlayer) : fakePlayer;
        if (config.realPlayer && !useFake) {
            if (!audioPlayer.start(executor)) {
                audioPlayer.markDown();
                App::logLine(App::LogLevel::Error, "player: the decode and audio threads didn't start, the page will say so");
            }
            App::logLine("player: %d kbit/s, %d s in memory at most %u KB, start lead %d ms, normalize %s", config.bitrate,
                config.memoryBufferSeconds, static_cast<unsigned>(App::AudioPlayer::memoryBudget(config.bitrate, config.memoryBufferSeconds) / 1024),
                config.startLeadMs, config.normalize ? "on" : "off, CONNECT_NORMALIZE=0");
            if (config.audioTrace)
                App::logLine("player: CONNECT_AUDIO_TRACE=1, an audio: trace line a second with levels in dBFS, no samples");
        } else
            App::logLine("player: the clock only%s", config.realPlayer ? "" : ", CONNECT_PLAYER=0");
        App::SessionDriver::Options options;
        options.persist = config.persist;
        options.connect = config.dealer;
        options.gzipPushes = config.gzipPushes;
        options.updateContext = config.updateContext;
        options.lyrics = config.lyrics;
        options.video = config.video;
        options.videoFullscreen = config.videoFullscreen;
        options.videoShape = config.videoShape;
        options.videoTypes = config.videoTypes;
        options.settings = settingsOf(config);
        options.keepSettings = config.keepSettings;
        options.webApi = config.webApi;
        options.pairCode = config.pairCode;
        options.catalogThread = config.catalogThread;
        options.pairing.mdnsJoinOnAddress = config.mdnsJoinOwn;
        options.softwareVersion = App::kServiceVersion;
        options.pairing.deviceName = App::kDeviceName;
        options.session.platform = config.apPlatform;
        if (!useFake) {
            options.pairing.address = connectNetwork();
            options.address = addressText;
        }
        App::SessionDriver::Parts parts { udp, listener, connector, http, clock, random, storage };
        parts.tls = &tls;
        parts.player = &player;
        parts.executor = &executor;
        parts.catalogHttp = &catalogHttp;
        App::SessionDriver sessionDriver(parts, options,
            [](const std::string& line) { App::logLine("%s", line.c_str()); });
        App::AppDriver& appDriver = useFake ? static_cast<App::AppDriver&>(fakeDriver) : sessionDriver;
        // The screensaver, with the now playing card. It outlives the engine thread, which reads it.
        Present::IdleScreen idle(*screen, true, [](const std::string& line) { App::logLine("%s", line.c_str()); });
        idle.showCard("/vol/content/screensaver-logo.png");
        App::IdleDriver driver(appDriver, Present::IdleScreen::shared());
        App::logLine("driver: %s", useFake ? "the fake one, CONNECT_FAKE_PHONE=1" : "the service");
        // The pairing and the session run on the network thread until the app closes.
        std::atomic<bool> networkRunning { !useFake };
        if (!useFake) {
            // Closing ends the request that's out, and the service still hears the device go.
            consoleHttp.setCancel(&networkClosing);
            cdn.setCancel(&networkClosing);
            executor.post(App::Row::Network, [&sessionDriver, &networkRunning, &consoleHttp] {
                sessionDriver.startNetwork();
                while (networkRunning)
                    sessionDriver.stepNetwork(50);
                consoleHttp.setCancel(nullptr);
                sessionDriver.stopNetwork();
            });
        }
        // The GamePad, read here at every frame so no press is lost while the engine thread is busy.
        // It outlives the engine thread.
        Present::GamePadInput input(screen.get());
        // The Wii Remotes and Pro Controllers, after the GamePad, which owns the sensor bar. The engine
        // thread finds them through AppRemotes::shared(), so they outlive it.
        Present::AppRemotes remotes(*screen, App::dataDir(), [](const char* line) { App::logLine("%s", line); });
        remotes.start();
        App::EngineThread engine(*screen, input, foregroundEvents, driver, clock, executor, config);
        bool leaving = false;
        if (!startedOrShown(*screen, engine.start(), "the engine thread didn't start")) {
            // The reason has been up for its 10 s. The Menu ends the loop and the exit below stops what runs.
            leaving = true;
            SYSLaunchMenu();
        }
        Present::Heartbeat::Pulse mainPulse = Present::Heartbeat::watch("Main", Present::Heartbeat::mainStallMs());
        while (WHBProcIsRunning()) {
            mainPulse.beat();
            // The page asked to exit. Asking ProcUI for the Menu is the app's way out: it releases
            // the foreground, then ends the loop, and the engine thread shuts down after it.
            if (!leaving && engine.exitRequested()) {
                leaving = true;
                App::logLine("exit: asking ProcUI for the Wii U Menu");
                SYSLaunchMenu();
            }
            input.poll();
            idle.frame();
            remotes.frame();
            screen->frame();
        }
        Present::Heartbeat::remove();
        // From here a bad free is logged and leaked, not an abort that takes the console down.
        wiiu_malloc_exiting();
        // The audio thread feeds the sink, so it stops first, and the sink's voices and rings go
        // before the engine's shutdown quits AX.
        if (audioPlayer.shutdown())
            App::logLine("exit: player threads stopped, sink closed");
        else
            App::logLine(App::LogLevel::Error, "exit: player threads took over 1 s to stop, sink closed after them");
        engine.stop();
        Present::Heartbeat::stop();
        networkRunning = false;
        networkClosing = true;
        executor.stop();
    }

    screen.reset();
    App::logLine("%s closed", App::kAppName);
    App::closeLog();
    WHBProcShutdown();
    return 0;
}
