// Time, so the Mac can run a timeout without waiting for it.

#pragma once

#include <cstdint>

namespace App {

class Clock {
public:
    virtual ~Clock() = default;
    // Milliseconds since an arbitrary start that never goes backward.
    virtual uint64_t monotonicMs() const = 0;
    // Milliseconds since 1970-01-01 UTC, from the console's clock, which can be wrong.
    virtual uint64_t unixMs() const = 0;
    // How far unixMs() has been moved from the console's own clock, in ms, to match the service's.
    virtual int64_t unixOffsetMs() const { return 0; }
    virtual void sleepMs(uint32_t ms) = 0;
};

// The year of a Unix time in seconds, proleptic Gregorian.
inline int64_t unixYear(int64_t seconds)
{
    int64_t days = (seconds >= 0 ? seconds : seconds - 86399) / 86400 + 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t dayOfEra = days - era * 146097;
    int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    int64_t month = (5 * dayOfYear + 2) / 153;
    return yearOfEra + era * 400 + (month >= 10 ? 1 : 0);
}

// Before this the console's clock is taken as unset or wrong, and nothing that compares a date with
// it does: 2020-01-01 UTC.
constexpr int64_t kTrustedClockFloor = 1577836800;

} // namespace App
