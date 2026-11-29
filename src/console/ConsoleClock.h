// Clock on the console: OSGetSystemTime for the monotonic reading, the engine's clock_gettime for Unix
// time and OSSleepTicks for sleeping.

#pragma once

#include "Clock.h"

namespace App {

class ConsoleClock : public Clock {
public:
    uint64_t monotonicMs() const override;
    uint64_t unixMs() const override;
    void sleepMs(uint32_t ms) override;
};

} // namespace App
