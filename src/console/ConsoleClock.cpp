#include "ConsoleClock.h"

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <time.h>

namespace App {

uint64_t ConsoleClock::monotonicMs() const
{
    return OSTicksToMilliseconds(OSGetSystemTime());
}

uint64_t ConsoleClock::unixMs() const
{
    // The engine's clock_gettime: UTC with the console's offset taken off. OSTicksToMilliseconds on
    // OSGetTime() multiplies past 2^64 and lands in 2007.
    timespec now { };
    if (clock_gettime(CLOCK_REALTIME, &now) != 0 || now.tv_sec < 0)
        return 0;
    return static_cast<uint64_t>(now.tv_sec) * 1000 + static_cast<uint64_t>(now.tv_nsec / 1000000);
}

void ConsoleClock::sleepMs(uint32_t ms)
{
    OSSleepTicks(OSMillisecondsToTicks(ms));
}

} // namespace App
