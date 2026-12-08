#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

class Epub;

namespace reading {

// Where the reader goes for a position that came from a progress source.
struct ReaderTarget {
  int spine = -1;
  std::optional<uint32_t> visibleOffset;  // within the spine item
  float chapterFraction = -1.0f;          // used when the offset is unknown
};

enum class OfferKind : uint8_t { None, Jump, Ask };

struct ProgressOffer {
  OfferKind kind = OfferKind::None;
  ReaderTarget target;
  int chapterNumber = 0;  // 1-based contents position, for the prompt
  int percent = 0;        // book percent of the offered position
};

// The reader core's one hook for sources that keep reading progress somewhere
// else (the 微信读书 cloud; a KOReader sync server for local books). Every call comes from the
// main loop task; implementations keep network work in the background and
// never block the reader.
class ProgressSync {
 public:
  virtual ~ProgressSync() = default;

  // The book is loaded and its local position restored at `spine` (and
  // `visibleOffset` when progress.bin had one). Setting `start.spine` moves the
  // first page to a source position known without asking the network.
  virtual void opened(const Epub& epub, int spine, std::optional<uint32_t> visibleOffset, bool hasLocalProgress,
                      ReaderTarget& start) {}
  // A page is on screen; `fraction` is how far into the book it is.
  virtual void pageShown(const Epub& epub, int spine, uint32_t visibleOffset, float fraction) {}
  // From the reader loop: a source position to jump to now, or to offer.
  virtual ProgressOffer poll(const Epub& epub) { return {}; }
  // The outcome of the last offer: true when the reader moved there.
  virtual void resolve(bool jumped) {}
  virtual void closed() {}

  // The source that owns `path`, or nullptr for a book that syncs nowhere.
  static std::unique_ptr<ProgressSync> forBook(const std::string& path);
};

}  // namespace reading
