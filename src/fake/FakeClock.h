// A clock the test moves. sleepMs moves it, so a loop that sleeps for a timeout ends at once. The
// counters are atomic so a test with a second thread can read it.

#pragma once

#include "Clock.h"

#include <atomic>

namespace App {

class FakeClock : public Clock {
public:
    explicit FakeClock(uint64_t unixMs = 1700000000000ull)
        : m_unix(unixMs)
    {
    }

    uint64_t monotonicMs() const override { return m_mono.load(); }
    uint64_t unixMs() const override { return m_unix.load(); }
    void sleepMs(uint32_t ms) override { advance(ms); }
    void setUnixMs(uint64_t ms) { m_unix = ms; }
    void advance(uint64_t ms)
    {
        m_mono.fetch_add(ms);
        m_unix.fetch_add(ms);
    }

private:
    std::atomic<uint64_t> m_mono { 0 };
    std::atomic<uint64_t> m_unix;
};

} // namespace App
