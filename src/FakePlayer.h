// A Player with no sound: the position moves with the clock while it plays and stops at the
// duration, which counts as the end. A track with no duration known plays for kFakeDurationMs.
#pragma once

#include "Clock.h"
#include "Player.h"

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace App {

constexpr int64_t kFakeDurationMs = 180000;

class FakePlayer : public Player {
public:
    explicit FakePlayer(Clock& clock)
        : m_clock(clock)
    {
    }

    void load(const std::string& uri, int64_t durationMs, int64_t positionMs, bool play) override
    {
        m_uri = uri;
        m_duration = durationMs > 0 ? durationMs : kFakeDurationMs;
        m_base = std::min(std::max<int64_t>(positionMs, 0), m_duration);
        m_since = m_clock.monotonicMs();
        m_playing = play;
        ++m_loads;
        if (onLoad)
            onLoad();
    }
    void play() override
    {
        if (m_uri.empty() || m_playing)
            return;
        m_since = m_clock.monotonicMs();
        m_playing = true;
    }
    void pause() override
    {
        m_base = position();
        m_playing = false;
    }
    void seek(int64_t positionMs) override
    {
        m_base = std::min(std::max<int64_t>(positionMs, 0), m_duration);
        m_since = m_clock.monotonicMs();
    }
    void stop() override
    {
        m_uri.clear();
        m_playing = false;
        m_base = 0;
    }
    int64_t position() override
    {
        if (m_uri.empty())
            return 0;
        int64_t at = m_base + (m_playing ? static_cast<int64_t>(m_clock.monotonicMs() - m_since) : 0);
        return std::min(at, m_duration);
    }
    bool ended() override { return !m_uri.empty() && position() >= m_duration; }
    void preload(const std::string& uri, int64_t) override { preloads.push_back(uri); }
    PlayerFailure failure() override
    {
        PlayerFailure out;
        if (down) {
            out.kind = PlayerFailure::Kind::PlayerDown;
        } else if (silent) {
            out.kind = PlayerFailure::Kind::NoAudioOutput;
        } else if (refused.count(m_uri)) {
            out.kind = refusedKind;
            out.code = 1;
        }
        return out;
    }
    int foregroundChange() override
    {
        int event = homeEvent;
        homeEvent = 0;
        return event;
    }

    // The tests' handles: tracks whose key is refused, what preload() was given, and a HOME change
    // for the next foregroundChange().
    std::set<std::string> refused;
    PlayerFailure::Kind refusedKind { PlayerFailure::Kind::KeyRefused };
    bool down { false };
    // Every load is heard nowhere, as NoAudioOutput.
    bool silent { false };
    std::vector<std::string> preloads;
    // Called as load() runs, for a test that checks what happened before it.
    std::function<void()> onLoad;
    int homeEvent { 0 };

    // For the tests and the probe.
    const std::string& uri() const { return m_uri; }
    bool playing() const { return m_playing; }
    bool buffering() override { return m_buffering; }
    void setBuffering(bool on) { m_buffering = on; }
    int loads() const { return m_loads; }

private:
    Clock& m_clock;
    std::string m_uri;
    int64_t m_duration { kFakeDurationMs };
    int64_t m_base { 0 };
    uint64_t m_since { 0 };
    bool m_playing { false };
    bool m_buffering { false };
    int m_loads { 0 };
};

} // namespace App
