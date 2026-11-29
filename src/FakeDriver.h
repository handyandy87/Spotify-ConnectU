// A Connect::Driver with no service behind it: it walks the state machine and plays a short list of
// made-up tracks against a clock, so the page can be built and tested without a phone. The real
// player replaces it; the page sees the same snapshot and events from either.

#pragma once

#include "AppDriver.h"
#include "State.h"
#include "Storage.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace App {

class FakeDriver : public AppDriver {
public:
    // storage is where forgetAccount() wipes the credential, null for none.
    explicit FakeDriver(std::string deviceName, Storage* storage = nullptr);

    bool command(const Biscotti::Connect::CommandRequest&) override;
    Biscotti::Connect::Snapshot snapshot() override;
    std::vector<Biscotti::Connect::Event> takeEvents() override;
    // The fake player has no catalog: every request is refused.
    uint32_t catalog(const Biscotti::Connect::CatalogRequest&) override { return 0; }

    // The pairing server is up: the page shows what to do on the phone.
    void startPairing();
    void start() override { startPairing(); }
    // A phone paired and the session came up, with the made-up tracks queued.
    void simulatePhonePaired() override;
    // Moves the position along by the time since the last tick while it plays. A position event
    // goes out at most once a second.
    void tick(uint64_t nowMs) override;
    // An error the app can't carry on from.
    void fail(const std::string& message);

    State state();
    // What the settings view starts with.
    void setSettings(const Biscotti::Connect::Settings& settings) { m_snapshot.settings = settings; }

private:
    // All of these run with the lock held.
    void apply(Event);
    void emit(const char* type);
    void startTrack(size_t index);
    void moveTo(int delta);

    std::mutex m_lock;
    std::string m_deviceName;
    Storage* m_storage;
    StateMachine m_machine;
    Biscotti::Connect::Snapshot m_snapshot;
    std::vector<Biscotti::Connect::Track> m_library;
    std::vector<Biscotti::Connect::Event> m_events;
    size_t m_index { 0 };
    uint64_t m_lastTick { 0 };
    uint64_t m_lastPositionEvent { 0 };
    bool m_ticking { false };
};

} // namespace App
