// Random bytes: the DH private key, the device id and anything else that has to be unguessable.

#pragma once

#include <cstddef>
#include <cstdint>

namespace App {

class Random {
public:
    virtual ~Random() = default;
    // Fills the buffer. False when no entropy was to be had, and then nothing in the buffer is to be used.
    virtual bool fill(uint8_t* out, size_t size) = 0;
};

} // namespace App
