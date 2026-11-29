// The driver as the screensaver sees it: every call goes through to the app's driver, and the events
// on the way back tell the idle manager when audio plays and when the phone did something. A play,
// pause, mode or like change that the page or the GamePad didn't ask for in the last 2 s came from
// the phone, which wakes the screen only with IDLE_PHONE_COMMANDS_WAKE=1. A track change on its own
// is the music moving on.

#pragma once

#include "AppDriver.h"
#include "Idle.h"

#include <chrono>

namespace App {

class IdleDriver final : public AppDriver {
public:
    // manager can be nullptr, for IDLE=0.
    IdleDriver(AppDriver& driver, Present::IdleManager* manager)
        : m_driver(driver)
        , m_manager(manager)
    {
    }

    void start() override { m_driver.start(); }
    void tick(uint64_t nowMs) override { m_driver.tick(nowMs); }
    void simulatePhonePaired() override { m_driver.simulatePhonePaired(); }
    void pageReloaded() override { m_driver.pageReloaded(); }

    bool command(const Biscotti::Connect::CommandRequest& request) override
    {
        m_askedAt = now();
        return m_driver.command(request);
    }

    uint32_t catalog(const Biscotti::Connect::CatalogRequest& request) override { return m_driver.catalog(request); }

    Biscotti::Connect::Snapshot snapshot() override { return m_driver.snapshot(); }
    std::string playbackState() override { return m_driver.playbackState(); }

    std::vector<Biscotti::Connect::Event> takeEvents() override
    {
        auto events = m_driver.takeEvents();
        if (!m_manager)
            return events;
        bool fromPhone = false;
        for (auto& event : events) {
            if (event.type == "state") {
                m_audioPlaying = audioPlayingAfter(event.json, m_audioPlaying);
                m_manager->setAudioPlaying(m_audioPlaying);
            }
            if (event.type == "state" || event.type == "mode" || event.type == "liked")
                fromPhone = true;
        }
        if (fromPhone && now() - m_askedAt > kOwnCommandMs)
            m_manager->phoneCommand();
        return events;
    }

    // Whether audio plays after a state event. Playing and buffering say yes, paused and idle say no, and
    // the page's reconnecting and unavailable chips leave it as it was: the player goes on under them.
    static bool audioPlayingAfter(const std::string& json, bool was)
    {
        auto has = [&](const char* name) { return json.find(std::string("\"state\":\"") + name + "\"") != std::string::npos; };
        if (has("playing") || has("buffering"))
            return true;
        if (has("paused") || has("idle"))
            return false;
        return was;
    }

private:
    static constexpr double kOwnCommandMs = 2000;

    static double now()
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }

    AppDriver& m_driver;
    Present::IdleManager* m_manager;
    double m_askedAt { -1e12 };
    bool m_audioPlaying { false };
};

} // namespace App
