// gzip bodies the dealer sends when a message says Transfer-Encoding: gzip, through zlib, which the
// app links already. The output stops at a cap, so a small body can't inflate into the whole heap.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace App {

constexpr size_t kMaxInflated = 2 * 1024 * 1024;

// One gzip member's data. False when it isn't gzip, is cut short, fails its check or would come
// out longer than maxOut.
bool gunzip(const uint8_t* data, size_t size, std::vector<uint8_t>& out, size_t maxOut = kMaxInflated);

} // namespace App
