#pragma once
#include <cstdint>

// The resolved text-rendering configuration a reader hands to the layout
// engine. Section-cache validation keys on every field: a section file built
// with a different spec is discarded and rebuilt.
//
// Build one via CrossPointSettings::readerRenderSpec(width, height), which
// fills every field: the settings-derived ones from the store, the viewport
// from the caller. Taking the viewport as arguments is what keeps a spec from
// existing in a half-filled state — the 0 defaults below are a last-resort
// backstop (a 0x0 viewport lays out nothing), not an invitation to omit it.
struct ReaderRenderSpec {
  int fontId = 0;
  float lineCompression = 1.0f;
  // 段间距: extra space between paragraphs in quarter lines, 0..PARAGRAPH_SPACING_MAX (0, 1/4, 1/2, 3/4,
  // 1 line). The book's own paragraph margins collapse with it instead of adding to it.
  static constexpr uint8_t PARAGRAPH_SPACING_MAX = 4;
  uint8_t paragraphSpacing = 0;
  uint8_t paragraphIndentSpaces = 2;  // 首行缩进 in full-width cells, 0 = off
  int8_t characterSpacing = 0;
  uint8_t wordSpacingPercent = 100;
  uint8_t paragraphAlignment = 0;
  uint16_t viewportWidth = 0;
  uint16_t viewportHeight = 0;
  bool embeddedStyle = true;
  uint8_t imageRendering = 0;
  bool focusReadingEnabled = false;
};

// Whether two specs lay a chapter out alike: every field above (keep in step when adding one).
inline bool sameLayout(const ReaderRenderSpec& a, const ReaderRenderSpec& b) {
  return a.fontId == b.fontId && a.lineCompression == b.lineCompression && a.paragraphSpacing == b.paragraphSpacing &&
         a.paragraphIndentSpaces == b.paragraphIndentSpaces && a.characterSpacing == b.characterSpacing &&
         a.wordSpacingPercent == b.wordSpacingPercent && a.paragraphAlignment == b.paragraphAlignment &&
         a.viewportWidth == b.viewportWidth && a.viewportHeight == b.viewportHeight &&
         a.embeddedStyle == b.embeddedStyle && a.imageRendering == b.imageRendering &&
         a.focusReadingEnabled == b.focusReadingEnabled;
}

// Pixels 段间距 `level` puts between two paragraphs at a line height of `lineHeight` (level 2 = half a
// line, the former 段落额外间距). Shared by the layout engine and the settings preview.
constexpr int16_t paragraphGapPx(const int lineHeight, const uint8_t level) {
  const int clamped = level > ReaderRenderSpec::PARAGRAPH_SPACING_MAX ? ReaderRenderSpec::PARAGRAPH_SPACING_MAX : level;
  return static_cast<int16_t>(lineHeight * clamped / 4);
}
