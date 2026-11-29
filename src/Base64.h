// Standard base64 with padding, as the pairing's JSON and form fields carry it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace App {

std::string base64Encode(const uint8_t* data, size_t size);
// False on any character outside the alphabet, a length that isn't a multiple of 4 or padding
// anywhere but the end. out holds nothing useful then.
bool base64Decode(const std::string& text, std::vector<uint8_t>& out);

} // namespace App
