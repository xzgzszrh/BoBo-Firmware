#pragma once

#include <Arduino.h>
#include <VectorFontSupport.h>

#include <cstdint>
#include <bobo/time.h>
#if CROSSPOINT_VECTOR_FONTS
extern uint32_t g_ttfRasterCount;  // TtfEpdFont.cpp: glyphs rasterized since boot
#endif

// [PERF] log timeline of a book open and of each page turn (LOG_INF "PERF").
// Times are millis(); a field is 0 while nothing is pending.
namespace readerperf {
// Set when a book is requested (BoBo阅读 tap, shelf, home); cleared once its first page is up.
inline uint32_t openAt = 0;
// Set by the input that turned the page; cleared once that page is up.
inline uint32_t turnAt = 0;

inline uint32_t since(const uint32_t at) { return at ? bobo::time::millis() - at : 0; }
inline void noteOpenRequested() { openAt = bobo::time::millis(); }
inline uint32_t rasterCount() {
#if CROSSPOINT_VECTOR_FONTS
  return g_ttfRasterCount;
#else
  return 0;
#endif
}
}  // namespace readerperf
