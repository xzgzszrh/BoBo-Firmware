#pragma once
// 1-bit grayscale PNG for e-ink screenshots. Input rows are MSB-first, (w + 7) / 8 bytes per row,
// bit 1 = ink (black). The zlib stream is deflate with the fixed Huffman code and two match
// candidates (the byte before, the same byte one row up): a mostly white panel compresses to a few KB
// without a zlib dependency. Deterministic: the same frame always gives the same bytes.
#include <cstdint>
#include <vector>

namespace luasim {

std::vector<uint8_t> encodePng1(const uint8_t* inkBits, int width, int height);

}  // namespace luasim
