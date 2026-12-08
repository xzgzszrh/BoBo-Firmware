#pragma once
#include <Epub.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// A KOReader position placed in this book.
struct MappedPosition {
  int spine = -1;
  std::optional<uint32_t> visibleOffset;  // visible codepoints into the spine item
  float chapterFraction = -1.0f;          // share of the spine item, when no offset is known
  bool fromXPath = false;                 // the XPointer resolved; otherwise the percentage placed it
};

// Between reader positions (spine item + visible-text offset, the unit the
// section cache records page starts in) and KOReader progress (XPointer +
// whole-book percentage). The XPointer is the content anchor; the percentage
// is the fallback. Streams one spine item's XHTML (inflate window in PSRAM),
// so call it from a worker, never per page.
class ProgressMapper {
 public:
  // The XPointer for a reader position: from the visible offset when known,
  // else from the fraction into the item; at least /body/DocFragment[N]/body.
  static std::string toXPath(const Epub& epub, int spine, std::optional<uint32_t> visibleOffset, float intraSpine);

  // The reader position for a KOReader record. False when the book has no
  // spine to place it in.
  static bool fromXPath(const Epub& epub, const std::string& xpath, float percentage, MappedPosition& out);

  // Visible codepoints in a spine item, counted as page offsets are; 0 on failure.
  static size_t visibleChars(const Epub& epub, int spine);

 private:
  // Fallback XPointer from intra-spine progress by paragraph count:
  // /body/DocFragment[3]/body/p[42].
  static std::string generateXPath(const Epub& epub, int spine, float intraSpine);
};
