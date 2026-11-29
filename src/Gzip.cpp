#include "Gzip.h"

#include <zlib.h>

namespace App {

bool gunzip(const uint8_t* data, size_t size, std::vector<uint8_t>& out, size_t maxOut)
{
    out.clear();
    if (size < 18 || data[0] != 0x1f || data[1] != 0x8b)
        return false;
    z_stream stream = { };
    // 16 on top of the window size takes the gzip wrapper and nothing else.
    if (inflateInit2(&stream, 16 + MAX_WBITS) != Z_OK)
        return false;
    stream.next_in = const_cast<Bytef*>(data);
    stream.avail_in = static_cast<uInt>(size);
    uint8_t chunk[16384];
    int result = Z_OK;
    while (result == Z_OK) {
        stream.next_out = chunk;
        stream.avail_out = sizeof(chunk);
        result = inflate(&stream, Z_NO_FLUSH);
        if (result != Z_OK && result != Z_STREAM_END)
            break;
        size_t produced = sizeof(chunk) - stream.avail_out;
        if (out.size() + produced > maxOut) {
            result = Z_MEM_ERROR;
            break;
        }
        out.insert(out.end(), chunk, chunk + produced);
        if (result == Z_OK && !produced && !stream.avail_in) {
            result = Z_DATA_ERROR;
            break;
        }
    }
    inflateEnd(&stream);
    if (result != Z_STREAM_END) {
        out.clear();
        return false;
    }
    return true;
}

} // namespace App
