#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The parts of the USB font transfer (FontUsb.cpp, app-sdk/docs/font-protocol.md) that touch no
// hardware: chunk bookkeeping, CRC-32, hex digests, the size rules and the receive-buffer sizing.
// test/font_usb runs them on a PC.
namespace fontusb::logic {

inline constexpr uint32_t kMaxFileBytes = 64u * 1024 * 1024;  // font.open refuses larger files
inline constexpr uint64_t kCardReserve = 1024 * 1024;         // left free on the card after a file
inline constexpr uint32_t kIdleMs = 60000;                    // a session nobody continues ends
inline constexpr uint32_t kPayloadMs = 3000;                  // a chunk's bytes arrive within this
inline constexpr size_t kLineMax = 1024;                      // main.cpp's request line buffer
inline constexpr size_t kUsbPacket = 64;
// Chunk sizes font.begin offers, largest first. The last one fits HWCDC's default 256-byte queue
// together with its request line (about 110 bytes), so it needs no larger queue.
inline constexpr size_t kChunkSizes[] = {4096, 1024, 128};
inline constexpr size_t kDefaultRxBytes = 256;  // HWCDC::begin()'s receive queue
// Internal RAM left over after the larger receive queue (Wi-Fi, TLS and task stacks need it).
inline constexpr size_t kInternalHeadroom = 16 * 1024;

inline constexpr const char* kLicenseName = "LICENSE.txt";

// zlib's CRC-32 (python zlib.crc32, JavaScript implementations of it); chainable: crc32(crc32(0, a), b).
inline uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
  static constexpr uint32_t kNibble[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
                                           0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
                                           0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    crc = (crc >> 4) ^ kNibble[crc & 15];
    crc = (crc >> 4) ^ kNibble[crc & 15];
  }
  return ~crc;
}

// Exactly 64 hex digits (either case) -> 32 bytes.
inline bool sha256FromHex(const char* hex, uint8_t out[32]) {
  if (!hex || strlen(hex) != 64) return false;
  for (int i = 0; i < 64; ++i) {
    const char c = hex[i];
    int v = -1;
    if (c >= '0' && c <= '9') v = c - '0';
    if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    if (v < 0) return false;
    if (i % 2 == 0)
      out[i / 2] = static_cast<uint8_t>(v << 4);
    else
      out[i / 2] |= static_cast<uint8_t>(v);
  }
  return true;
}

inline void sha256ToHex(const uint8_t sha[32], char out[65]) {
  static constexpr char kDigits[] = "0123456789abcdef";
  for (int i = 0; i < 32; ++i) {
    out[2 * i] = kDigits[sha[i] >> 4];
    out[2 * i + 1] = kDigits[sha[i] & 15];
  }
  out[64] = '\0';
}

inline bool isLicense(const char* name) { return name && strcmp(name, kLicenseName) == 0; }

// The file being received: what is on the card and the last chunk written.
struct FileProgress {
  uint32_t size = 0;     // declared by font.open
  uint32_t written = 0;  // bytes on the card
  uint32_t lastOff = 0;  // the last chunk written (lastLen 0: none yet)
  uint32_t lastLen = 0;
  uint32_t lastCrc = 0;
};

enum class Chunk : uint8_t {
  Write,    // the next bytes of the file
  Repeat,   // the last chunk again (its reply was lost): answered, not written twice
  Offset,   // not where the file stands: the host continues at `written`
  TooLong,  // runs past the size font.open declared
};

// What to do with a chunk whose CRC already matched its payload.
inline Chunk classifyChunk(const FileProgress& f, const uint32_t off, const uint32_t len, const uint32_t crc) {
  if (f.lastLen != 0 && off == f.lastOff && len == f.lastLen && off + len == f.written)
    return crc == f.lastCrc ? Chunk::Repeat : Chunk::Offset;
  if (off != f.written) return Chunk::Offset;
  if (static_cast<uint64_t>(f.written) + len > f.size) return Chunk::TooLong;
  return Chunk::Write;
}

inline void noteWritten(FileProgress& f, const uint32_t off, const uint32_t len, const uint32_t crc) {
  f.written = off + len;
  f.lastOff = off;
  f.lastLen = len;
  f.lastCrc = crc;
}

// font.open: the card keeps kCardReserve after the file. freeBytes 0 = unknown (the card did not say):
// the write itself then reports a full card.
inline bool roomFor(const uint64_t freeBytes, const uint32_t size) {
  return freeBytes == 0 || freeBytes >= size + kCardReserve;
}

// HWCDC's receive queue for chunks of `chunk` bytes: the request line, the whole payload and one USB
// packet of slack fit even when the main loop reads none of it until the line is complete.
inline constexpr size_t rxBytesFor(const size_t chunk) { return chunk + kLineMax + kUsbPacket; }

// A font.data request line with every number at its widest is 106 bytes.
inline constexpr size_t kDataLineMax = 112;
inline constexpr size_t kSmallestChunk = kChunkSizes[sizeof(kChunkSizes) / sizeof(kChunkSizes[0]) - 1];
static_assert(kSmallestChunk + kDataLineMax <= kDefaultRxBytes, "the smallest chunk fits the default queue");

// The default queue holds a font.data line and a chunk this small.
inline constexpr bool needsLargerRx(const size_t chunk) { return chunk + kDataLineMax > kDefaultRxBytes; }

// The largest chunk whose receive queue fits the largest free internal block with headroom to
// spare; the smallest one needs no larger queue.
inline size_t pickChunkMax(const size_t largestInternalBlock) {
  for (const size_t chunk : kChunkSizes) {
    if (!needsLargerRx(chunk) || rxBytesFor(chunk) + kInternalHeadroom <= largestInternalBlock) return chunk;
  }
  return kSmallestChunk;
}

}  // namespace fontusb::logic
