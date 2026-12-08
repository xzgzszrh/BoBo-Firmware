#include "KOReaderProgressSync.h"

#include <Epub.h>

#include <algorithm>

#include "KOReaderSync.h"

namespace {
// The share of spine item `spine` a whole-book fraction lands at.
float chapterFractionOf(const Epub& epub, const int spine, const float bookFraction) {
  const size_t before = spine > 0 ? epub.getCumulativeSpineItemSize(spine - 1) : 0;
  const size_t size = epub.getCumulativeSpineItemSize(spine) - before;
  if (size == 0) return 0.0f;
  const float into = std::clamp(bookFraction, 0.0f, 1.0f) * static_cast<float>(epub.getBookSize()) -
                     static_cast<float>(before);
  return std::clamp(into / static_cast<float>(size), 0.0f, 1.0f);
}
}  // namespace

KOReaderProgressSync::~KOReaderProgressSync() { closed(); }

void KOReaderProgressSync::opened(const Epub& epub, const int spine, const std::optional<uint32_t> visibleOffset,
                                  const bool hasLocalProgress, reading::ReaderTarget&) {
  kosync::Position at;
  at.spine = spine;
  at.offset = visibleOffset;
  at.percent = std::clamp(epub.calculateProgress(spine, 0.0f), 0.0f, 1.0f);
  kosync::bookOpened(epub.getPath(), epub.getCachePath(), at, hasLocalProgress);
  open_ = true;
}

void KOReaderProgressSync::pageShown(const Epub& epub, const int spine, const uint32_t visibleOffset,
                                     const float fraction) {
  if (!open_) return;
  kosync::Position at;
  at.spine = spine;
  at.offset = visibleOffset;
  at.percent = std::clamp(fraction, 0.0f, 1.0f);
  at.chapterFraction = chapterFractionOf(epub, spine, fraction);
  kosync::notePosition(at);
}

reading::ProgressOffer KOReaderProgressSync::poll(const Epub&) { return open_ ? kosync::poll() : reading::ProgressOffer{}; }

void KOReaderProgressSync::resolve(const bool jumped) {
  if (open_) kosync::resolveOffer(jumped);
}

void KOReaderProgressSync::closed() {
  if (!open_) return;
  open_ = false;
  kosync::bookClosed();
}
