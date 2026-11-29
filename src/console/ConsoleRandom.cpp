#include "ConsoleRandom.h"

#include <unistd.h>

namespace App {

bool ConsoleRandom::fill(uint8_t* out, size_t size)
{
    // getentropy takes at most 256 bytes.
    uint8_t chunk[256];
    for (size_t done = 0; done < size;) {
        size_t take = size - done < sizeof(chunk) ? size - done : sizeof(chunk);
        if (getentropy(chunk, take))
            return false;
        for (size_t i = 0; i < take; ++i)
            out[done + i] = chunk[i];
        done += take;
    }
    return true;
}

} // namespace App
