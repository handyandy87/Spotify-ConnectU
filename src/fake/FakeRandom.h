// A repeatable byte stream (xorshift64*) for tests. Not random.

#pragma once

#include "Random.h"

namespace App {

class FakeRandom : public Random {
public:
    explicit FakeRandom(uint64_t seed = 0x9e3779b97f4a7c15ull)
        : m_state(seed ? seed : 1)
    {
    }

    bool fill(uint8_t* out, size_t size) override
    {
        if (m_failing)
            return false;
        for (size_t i = 0; i < size; ++i) {
            m_state ^= m_state >> 12;
            m_state ^= m_state << 25;
            m_state ^= m_state >> 27;
            out[i] = static_cast<uint8_t>((m_state * 0x2545f4914f6cdd1dull) >> 56);
        }
        return true;
    }
    // Makes fill() fail, as a console with no entropy would.
    void setFailing(bool failing) { m_failing = failing; }

private:
    uint64_t m_state;
    bool m_failing { false };
};

} // namespace App
