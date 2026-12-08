// See png1.h.
#include "png1.h"

#include <cstddef>

namespace luasim {
namespace {

struct Bits {
  std::vector<uint8_t>& out;
  uint32_t acc = 0;
  int n = 0;
  void put(uint32_t v, int len) {  // LSB-first
    acc |= v << n;
    n += len;
    while (n >= 8) {
      out.push_back(static_cast<uint8_t>(acc));
      acc >>= 8;
      n -= 8;
    }
  }
  void huff(uint32_t code, int len) {  // Huffman codes go MSB-first
    uint32_t r = 0;
    for (int i = 0; i < len; ++i) r |= ((code >> i) & 1u) << (len - 1 - i);
    put(r, len);
  }
  void flush() {
    if (n > 0) out.push_back(static_cast<uint8_t>(acc));
    acc = 0;
    n = 0;
  }
};

void literal(Bits& b, const int sym) {
  if (sym < 144) b.huff(0x30 + sym, 8);
  else if (sym < 256) b.huff(0x190 + (sym - 144), 9);
  else if (sym < 280) b.huff(sym - 256, 7);
  else b.huff(0xC0 + (sym - 280), 8);
}

constexpr int kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                              31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr int kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                               193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void match(Bits& b, const int len, const int dist) {
  int li = 28;
  while (kLenBase[li] > len) --li;
  literal(b, 257 + li);
  if (kLenExtra[li]) b.put(static_cast<uint32_t>(len - kLenBase[li]), kLenExtra[li]);
  int di = 29;
  while (kDistBase[di] > dist) --di;
  b.huff(static_cast<uint32_t>(di), 5);
  if (kDistExtra[di]) b.put(static_cast<uint32_t>(dist - kDistBase[di]), kDistExtra[di]);
}

std::vector<uint8_t> deflateFixed(const std::vector<uint8_t>& raw, const int stride) {
  std::vector<uint8_t> out = {0x78, 0x01};
  Bits b{out};
  b.put(1, 1);  // BFINAL
  b.put(1, 2);  // BTYPE = fixed Huffman
  const size_t n = raw.size();
  const int dists[2] = {1, stride};
  for (size_t i = 0; i < n;) {
    int bestLen = 0, bestDist = 0;
    for (const int d : dists) {
      if (d <= 0 || static_cast<size_t>(d) > i || d > 32768) continue;
      int len = 0;
      while (len < 258 && i + len < n && raw[i + len] == raw[i + len - d]) ++len;
      if (len > bestLen) bestLen = len, bestDist = d;
    }
    if (bestLen >= 3) {
      match(b, bestLen, bestDist);
      i += static_cast<size_t>(bestLen);
    } else {
      literal(b, raw[i]);
      ++i;
    }
  }
  literal(b, 256);
  b.flush();
  uint32_t a = 1, s = 0;
  for (const uint8_t v : raw) {
    a = (a + v) % 65521;
    s = (s + a) % 65521;
  }
  const uint32_t adler = (s << 16) | a;
  for (int sh = 24; sh >= 0; sh -= 8) out.push_back(static_cast<uint8_t>(adler >> sh));
  return out;
}

uint32_t crc32(const uint8_t* data, const size_t n, uint32_t crc) {
  for (size_t i = 0; i < n; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return crc;
}

void be32(std::vector<uint8_t>& out, const uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

void chunk(std::vector<uint8_t>& png, const char* type, const std::vector<uint8_t>& body) {
  be32(png, static_cast<uint32_t>(body.size()));
  const size_t at = png.size();
  png.insert(png.end(), type, type + 4);
  png.insert(png.end(), body.begin(), body.end());
  be32(png, ~crc32(png.data() + at, png.size() - at, 0xFFFFFFFFu));
}

}  // namespace

std::vector<uint8_t> encodePng1(const uint8_t* inkBits, const int width, const int height) {
  const int rowBytes = (width + 7) / 8;
  std::vector<uint8_t> raw;
  raw.reserve(static_cast<size_t>(rowBytes + 1) * static_cast<size_t>(height));
  const int padBits = rowBytes * 8 - width;
  for (int y = 0; y < height; ++y) {
    raw.push_back(0);  // filter: none
    const uint8_t* row = inkBits + static_cast<size_t>(y) * rowBytes;
    for (int x = 0; x < rowBytes; ++x) {
      uint8_t v = static_cast<uint8_t>(~row[x]);  // PNG gray 1-bit: 0 = black, 1 = white
      if (x == rowBytes - 1 && padBits) v |= static_cast<uint8_t>((1u << padBits) - 1u);
      raw.push_back(v);
    }
  }
  std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  std::vector<uint8_t> header;
  be32(header, static_cast<uint32_t>(width));
  be32(header, static_cast<uint32_t>(height));
  header.insert(header.end(), {1, 0, 0, 0, 0});  // 1 bit, grayscale
  chunk(png, "IHDR", header);
  chunk(png, "IDAT", deflateFixed(raw, rowBytes + 1));
  chunk(png, "IEND", {});
  return png;
}

}  // namespace luasim
