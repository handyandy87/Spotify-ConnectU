// Overwrites a secret with zeros and empties it. The writes are volatile, so the compiler keeps
// them even when nothing reads the bytes again.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace App {

inline void wipeMemory(void* data, size_t size)
{
    volatile uint8_t* bytes = static_cast<uint8_t*>(data);
    for (size_t i = 0; i < size; ++i)
        bytes[i] = 0;
}

inline void wipeBytes(std::vector<uint8_t>& bytes)
{
    wipeMemory(bytes.data(), bytes.size());
    bytes.clear();
}

inline void wipeString(std::string& text)
{
    if (!text.empty())
        wipeMemory(&text[0], text.size());
    text.clear();
}

} // namespace App
