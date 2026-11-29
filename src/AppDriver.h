// What the engine thread needs from a driver beyond the bridge's: a start once the page is up and a
// tick each frame. FakeDriver and SessionDriver are the two.

#pragma once

#include "ConnectModel.h"

#include <cstdint>

namespace App {

class AppDriver : public Biscotti::Connect::Driver {
public:
    // The page is up.
    virtual void start() = 0;
    // Each frame on the engine thread.
    virtual void tick(uint64_t nowMs) = 0;
    // The page loaded again with nothing it had, so what came only as events goes out again.
    virtual void pageReloaded() { }
    // The player's own state, which the snapshot's "reconnecting" hides while the device signs in
    // again behind it.
    virtual std::string playbackState() { return snapshot().state; }
    // Only the fake driver has a phone to fake.
    virtual void simulatePhonePaired() { }
    // Pure here so a driver that wraps another can't drop it and leave every catalog request refused.
    uint32_t catalog(const Biscotti::Connect::CatalogRequest&) override = 0;
};

} // namespace App
