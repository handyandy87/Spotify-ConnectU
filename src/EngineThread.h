// The engine thread: the app's page in a Tab, the GamePad, and the player driver. It runs on core 1
// with JavaScriptCore's own threads, since the collector stops the threads it scans by keeping that
// core to itself, and it only reaches the main thread through the Screen.

#pragma once

#include "Clock.h"
#include "Config.h"
#include "AppDriver.h"
#include "Foreground.h"
#include "GamePadInput.h"
#include "Screen.h"
#include "console/ConsoleExecutor.h"

#include <atomic>
#include <coreinit/thread.h>

namespace App {

class EngineThread {
public:
    // input is the GamePad the main thread reads at every frame, taken in order on this thread.
    // foreground has ProcUI's release and acquire from the main thread's callbacks, which this
    // thread takes in order and hands the page. The driver, clock and executor outlive the thread.
    EngineThread(Present::Screen&, Present::GamePadInput& input, Present::ForegroundEvents& foreground,
        AppDriver&, Clock&, ConsoleExecutor&, const Config&);
    ~EngineThread();

    EngineThread(const EngineThread&) = delete;
    EngineThread& operator=(const EngineThread&) = delete;

    // Starts the thread. False when it couldn't be made.
    bool start();
    // Asks the thread to finish and waits for it.
    void stop();

    // The page asked to leave, with window.wiiu.exit(). The main thread answers by asking ProcUI
    // for the Wii U Menu and keeps running its loop until ProcUI says to stop.
    bool exitRequested() const { return m_exitRequested; }

private:
    static int threadMain(int, const char** argv);

    Present::Screen& m_screen;
    Present::GamePadInput& m_input;
    Present::ForegroundEvents& m_foreground;
    AppDriver& m_driver;
    Clock& m_clock;
    ConsoleExecutor& m_executor;
    const Config& m_config;
    OSThread m_thread;
    void* m_stack { nullptr };
    bool m_started { false };
    std::atomic<bool> m_quitting { false };
    std::atomic<bool> m_exitRequested { false };
};

} // namespace App
