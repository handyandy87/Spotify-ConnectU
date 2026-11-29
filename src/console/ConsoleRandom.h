// Random on the console: getentropy from libwiiucompat, which is timing noise put through checks
// and takes a few milliseconds a byte, so ask for what a key needs and no more.

#pragma once

#include "Random.h"

namespace App {

class ConsoleRandom : public Random {
public:
    bool fill(uint8_t* out, size_t size) override;
};

} // namespace App
