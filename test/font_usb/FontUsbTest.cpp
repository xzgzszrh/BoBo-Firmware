// Host test of the USB font transfer's pure parts (src/debug/FontUsbLogic.h) and the name and format
// checks it relies on (src/FontInstaller.cpp, built against stubs). Run: sh test/font_usb/run.sh
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "FontInstaller.h"
#include "debug/FontUsbLogic.h"

namespace logic = fontusb::logic;

namespace {

int failures = 0;

void check(const bool ok, const char* what, const int line) {
  if (ok) return;
  std::printf("FAIL line %d: %s\n", line, what);
  ++failures;
}
#define CHECK(x) check((x), #x, __LINE__)

// Bitwise CRC-32 (reflected 0xEDB88320), the definition the nibble table must match.
uint32_t referenceCrc(const uint8_t* p, size_t n) {
  uint32_t crc = 0xFFFFFFFFu;
  while (n--) {
    crc ^= *p++;
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

const uint8_t* bytes(const char* s) { return reinterpret_cast<const uint8_t*>(s); }

void testCrc() {
  CHECK(logic::crc32(0, bytes("123456789"), 9) == 0xCBF43926u);  // the CRC-32 check value
  CHECK(logic::crc32(0, nullptr, 0) == 0);
  std::vector<uint8_t> data(4096 + 37);
  uint32_t seed = 12345;
  for (auto& b : data) {
    seed = seed * 1103515245u + 12345u;
    b = static_cast<uint8_t>(seed >> 16);
  }
  CHECK(logic::crc32(0, data.data(), data.size()) == referenceCrc(data.data(), data.size()));
  // Chainable as zlib.crc32(b, zlib.crc32(a)).
  const uint32_t first = logic::crc32(0, data.data(), 1000);
  CHECK(logic::crc32(first, data.data() + 1000, data.size() - 1000) == logic::crc32(0, data.data(), data.size()));
}

void testHex() {
  const char* hex = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";  // sha256("")
  uint8_t sha[32];
  CHECK(logic::sha256FromHex(hex, sha));
  CHECK(sha[0] == 0xe3 && sha[31] == 0x55);
  char back[65];
  logic::sha256ToHex(sha, back);
  CHECK(strcmp(back, hex) == 0);
  CHECK(logic::sha256FromHex("E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855", sha));
  CHECK(sha[0] == 0xe3);
  CHECK(!logic::sha256FromHex("e3b0", sha));
  CHECK(!logic::sha256FromHex(nullptr, sha));
  CHECK(!logic::sha256FromHex("g3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", sha));
  CHECK(!logic::sha256FromHex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b8550", sha));
}

void testChunks() {
  using logic::Chunk;
  logic::FileProgress f;
  f.size = 10000;
  CHECK(logic::classifyChunk(f, 5, 100, 1) == Chunk::Offset);  // a fresh file starts at 0
  CHECK(logic::classifyChunk(f, 0, 4096, 11) == Chunk::Write);
  logic::noteWritten(f, 0, 4096, 11);
  CHECK(f.written == 4096);
  // The reply was lost and the host sends the same chunk again: answered, not written twice.
  CHECK(logic::classifyChunk(f, 0, 4096, 11) == Chunk::Repeat);
  // Same place, other bytes: not a repeat, the host continues at `written`.
  CHECK(logic::classifyChunk(f, 0, 4096, 12) == Chunk::Offset);
  CHECK(logic::classifyChunk(f, 0, 100, 13) == Chunk::Offset);
  CHECK(logic::classifyChunk(f, 8192, 100, 14) == Chunk::Offset);
  CHECK(logic::classifyChunk(f, 4096, 4096, 15) == Chunk::Write);
  logic::noteWritten(f, 4096, 4096, 15);
  CHECK(logic::classifyChunk(f, 0, 4096, 11) == Chunk::Offset);  // only the last chunk counts as a repeat
  CHECK(logic::classifyChunk(f, 8192, 4096, 16) == Chunk::TooLong);
  CHECK(logic::classifyChunk(f, 8192, 1808, 17) == Chunk::Write);
  logic::noteWritten(f, 8192, 1808, 17);
  CHECK(f.written == f.size);
  CHECK(logic::classifyChunk(f, 8192, 1808, 17) == Chunk::Repeat);
  CHECK(logic::classifyChunk(f, 10000, 1, 18) == Chunk::TooLong);
  // Near the 32-bit limit the sum must not wrap.
  logic::FileProgress big;
  big.size = 0xFFFFFFF0u;
  big.written = 0xFFFFFFF0u;
  CHECK(logic::classifyChunk(big, 0xFFFFFFF0u, 0x20, 1) == Chunk::TooLong);
}

void testRules() {
  CHECK(logic::roomFor(0, 5000000));  // the card did not say: the write reports a full card
  CHECK(logic::roomFor(5000000ull + logic::kCardReserve, 5000000));
  CHECK(!logic::roomFor(5000000ull + logic::kCardReserve - 1, 5000000));
  CHECK(logic::isLicense("LICENSE.txt"));
  CHECK(!logic::isLicense("license.txt"));
  CHECK(!logic::isLicense(nullptr));

  CHECK(logic::rxBytesFor(4096) == 4096 + 1024 + 64);
  CHECK(!logic::needsLargerRx(128));
  CHECK(logic::needsLargerRx(1024));
  CHECK(logic::needsLargerRx(4096));
  CHECK(logic::pickChunkMax(200 * 1024) == 4096);
  CHECK(logic::pickChunkMax(logic::rxBytesFor(4096) + logic::kInternalHeadroom) == 4096);
  CHECK(logic::pickChunkMax(logic::rxBytesFor(4096) + logic::kInternalHeadroom - 1) == 1024);
  CHECK(logic::pickChunkMax(logic::rxBytesFor(1024) + logic::kInternalHeadroom - 1) == 128);
  CHECK(logic::pickChunkMax(0) == 128);
}

void testNames() {
  CHECK(FontInstaller::isValidFamilyName("BoBoSerifSC"));
  CHECK(FontInstaller::isValidFamilyName("BoBoSerifSC-Full"));
  CHECK(FontInstaller::isValidFamilyName("\xE9\x9C\x9E\xE9\xB9\x9C\xE6\x96\x87\xE6\xA5\xB7"));  // 霞鹜文楷
  CHECK(FontInstaller::isValidFamilyName("Noto Serif"));
  CHECK(!FontInstaller::isValidFamilyName(""));
  CHECK(!FontInstaller::isValidFamilyName(nullptr));
  CHECK(!FontInstaller::isValidFamilyName(".hidden"));
  CHECK(!FontInstaller::isValidFamilyName("_dl_BoBoSerifSC"));  // a staging folder
  CHECK(!FontInstaller::isValidFamilyName("a/b"));
  CHECK(!FontInstaller::isValidFamilyName("a\\b"));
  CHECK(!FontInstaller::isValidFamilyName(".."));
  CHECK(!FontInstaller::isValidFamilyName("a..b"));
  CHECK(!FontInstaller::isValidFamilyName("a:b"));
  CHECK(!FontInstaller::isValidFamilyName("tab\there"));
  CHECK(!FontInstaller::isValidFamilyName("dot."));
  CHECK(!FontInstaller::isValidFamilyName("space "));
  const std::string longest(63, 'a');
  CHECK(FontInstaller::isValidFamilyName(longest.c_str()));
  CHECK(!FontInstaller::isValidFamilyName((longest + "a").c_str()));

  CHECK(FontInstaller::isValidFontFilename("BoBoSerifSC-Regular.ttf"));
  CHECK(FontInstaller::isValidFontFilename("Font_Bold.OTF"));
  CHECK(FontInstaller::isValidFontFilename("Font_14.cpfont"));
  CHECK(!FontInstaller::isValidFontFilename("LICENSE.txt"));  // FontUsb takes it by its exact name
  CHECK(!FontInstaller::isValidFontFilename("files.sha256"));
  CHECK(!FontInstaller::isValidFontFilename("name.txt"));
  CHECK(!FontInstaller::isValidFontFilename("../x.ttf"));
  CHECK(!FontInstaller::isValidFontFilename("dir/x.ttf"));
  CHECK(!FontInstaller::isValidFontFilename("a b.ttf"));
  CHECK(!FontInstaller::isValidFontFilename("a.b.ttf"));
  CHECK(!FontInstaller::isValidFontFilename(".ttf"));
  CHECK(!FontInstaller::isValidFontFilename("x.ttc"));
  CHECK(!FontInstaller::isValidFontFilename(""));
}

void testMagic() {
  using F = FontInstaller::FontFormat;
  const uint8_t trueType[8] = {0x00, 0x01, 0x00, 0x00, 0x00, 0x12, 0x01, 0x00};
  const uint8_t apple[8] = {'t', 'r', 'u', 'e', 0, 0x10, 0, 0};
  const uint8_t cff[8] = {'O', 'T', 'T', 'O', 0, 0x0d, 0, 0x80};
  const uint8_t ttc[8] = {'t', 't', 'c', 'f', 0, 1, 0, 0};
  const uint8_t cpfont[8] = {'C', 'P', 'F', 'O', 'N', 'T', 0, 0};
  const uint8_t text[8] = {'h', 'e', 'l', 'l', 'o', ' ', ' ', ' '};
  CHECK(FontInstaller::sniffFormat(trueType, 8) == F::TrueType);
  CHECK(FontInstaller::sniffFormat(apple, 8) == F::TrueType);
  CHECK(FontInstaller::sniffFormat(cff, 8) == F::Cff);
  CHECK(FontInstaller::sniffFormat(ttc, 8) == F::Collection);
  CHECK(FontInstaller::sniffFormat(cpfont, 8) == F::CpFont);
  CHECK(FontInstaller::sniffFormat(text, 8) == F::Unknown);
  CHECK(FontInstaller::hasFontMagic(trueType, 8));
  CHECK(!FontInstaller::hasFontMagic(cff, 8));
  CHECK(!FontInstaller::hasFontMagic(ttc, 8));
  CHECK(!FontInstaller::hasFontMagic(trueType, 7));
}

}  // namespace

int main() {
  testCrc();
  testHex();
  testChunks();
  testRules();
  testNames();
  testMagic();
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("font_usb: all checks passed\n");
  return 0;
}
