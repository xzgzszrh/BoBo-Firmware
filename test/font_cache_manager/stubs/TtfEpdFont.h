#pragma once

#include <Utf8.h>

#include <cstdint>
#include <set>

#define CROSSPOINT_VECTOR_FONTS 1

// Model the vector font's persistent per-style cache and count rasterizations.
class TtfEpdFont {
 public:
  std::set<uint32_t> glyphs[4];
  unsigned rasterizations = 0;
  unsigned releases = 0;

  void clearCache() {
    for (auto& face : glyphs) face.clear();
  }
  void releaseResidentCaches() {
    clearCache();
    ++releases;
  }
  bool build(const char* text) {
    glyphs[0].clear();
    return addCoverage(text);
  }
  bool addCoverage(const char* text, uint8_t styleMask = 1) {
    for (uint8_t style = 0; style < 4; ++style) {
      if (!(styleMask & (1 << style))) continue;
      const auto* cursor = reinterpret_cast<const unsigned char*>(text);
      while (*cursor) {
        if (glyphs[style].insert(utf8NextCodepoint(&cursor)).second) ++rasterizations;
      }
    }
    return true;
  }
};
