#include "WeReadProgressSync.h"

#include <Epub.h>
#include <bobo/log.h>
#include <cstdint>
#include <optional>
#include <string>
#include <Memory.h>
#include <WeReadStore.h>
#include <WeReadXhtmlCodec.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
using WeReadReadingSync::CloudMark;

CloudMark markOf(const WeReadStore::CloudPosition& cached) {
  return {cached.chapterUid, cached.chapterIndex, cached.chapterOffset, std::min<uint32_t>(100, cached.percent),
          cached.updatedAt};
}

// Same place in visible characters: same spine, offsets within the tolerance.
bool samePlace(const reading::ReaderTarget& target, const int spine, const uint32_t visibleOffset) {
  return target.spine == spine && target.visibleOffset.has_value() &&
         reading::nearOffset(*target.visibleOffset, visibleOffset, reading::kSameVisibleOffset);
}
}  // namespace

WeReadProgressSync::WeReadProgressSync(const char* bookId) { snprintf(bookId_, sizeof(bookId_), "%s", bookId); }

WeReadProgressSync::~WeReadProgressSync() { closed(); }

bool WeReadProgressSync::targetFor(const char* bookId, const Epub& epub, const CloudMark& mark,
                                   reading::ReaderTarget& out, int& chapterNumber) {
  if (!mark.chapterUid) return false;
  const std::string bookDir = WeReadStore::bookDirectory(bookId);
  bobo::storage::File toc;
  uint32_t count = 0;
  auto record = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!record || !WeReadStore::openToc(WeReadStore::tocPath(bookId), toc, count)) return false;
  const bool legacy = WeReadStore::legacyPackagedBook(bookDir);
  for (uint32_t i = 0; i < count; ++i) {
    if (!WeReadStore::readTocRecord(toc, i, *record) || strtoul(record->chapterUid, nullptr, 10) != mark.chapterUid)
      continue;
    const uint32_t targetIndex = legacy ? record->chapterIdx : i;
    for (int spine = 0; spine < epub.getSpineItemsCount(); ++spine) {
      uint32_t index = 0;
      if (!WeReadStore::parseGeneratedChapterHref(epub.getSpineItem(spine).href, index) || index != targetIndex)
        continue;
      out = {};
      out.spine = spine;
      chapterNumber = static_cast<int>(i) + 1;
      uint32_t visible = 0;
      const auto source =
          WeReadStore::nativeSourceChapterPath(bookDir, WeReadStore::sourceChapterIndex(bookDir, i, *record));
      if (WeReadXhtmlCodec::nativeToVisibleOffset(source, mark.chapterOffset, visible)) {
        out.visibleOffset = visible;
      } else if (record->wordCount > 0) {
        // Chapter not on the card yet: land at the same share of it.
        out.chapterFraction = std::clamp(static_cast<float>(mark.chapterOffset) / record->wordCount, 0.0f, 1.0f);
      }
      return true;
    }
    return false;
  }
  return false;
}

void WeReadProgressSync::opened(const Epub& epub, const int spine, const std::optional<uint32_t> visibleOffset,
                                const bool hasLocalProgress, reading::ReaderTarget& start) {
  WeReadReadingSync::begin(bookId_);
  open_ = true;
  WeReadReadingSync::requestCloudCheck();
  auto record = makeUniqueNoThrow<WeReadReadingSync::Ledger>();
  if (!record || !WeReadReadingSync::openRecord(*record)) return;

  // What is known without the network: a recent read of the cloud, else a
  // position an earlier sync held for this open.
  CloudMark mark;
  WeReadStore::CloudPosition cached;
  if (WeReadStore::findCloudPosition(bookId_, cached) && WeReadStore::cloudPositionFresh(cached))
    mark = markOf(cached);
  else if (WeReadReadingSync::hasMark(record->held))
    mark = record->held;
  if (!WeReadReadingSync::offerable(mark)) return;

  reading::ReaderTarget target;
  int chapterNumber = 0;
  if (!targetFor(bookId_, epub, mark, target, chapterNumber)) return;
  // The page about to be shown; without a saved offset, the record's.
  const uint32_t localOffset = visibleOffset.value_or(spine == static_cast<int>(record->position.spine)
                                                          ? record->position.visibleOffset
                                                          : 0);
  reading::SyncFacts facts;
  facts.samePosition = hasLocalProgress && samePlace(target, spine, localOffset);
  facts.localMoved = WeReadReadingSync::pendingPosition(*record);
  facts.localMovedAt = record->localChangedAt;
  facts.cloudMoved = WeReadReadingSync::cloudMoved(record->seen, mark) || !hasLocalProgress;
  facts.cloudUpdatedAt = mark.updatedAt;
  const auto verdict = reading::decideSync(facts);
  const bool further = !hasLocalProgress || mark.percent > record->position.percent;
  const auto action = reading::syncAction(verdict, true, false, further);
  LOG_INF("RDSYNC", "Open book=%s verdict=%u action=%u local=%d/%u cloud=%d/%u %u%%", bookId_, unsigned(verdict),
          unsigned(action), spine, localOffset, target.spine, target.visibleOffset.value_or(0), mark.percent);
  if (action == reading::SyncAction::Jump) {
    start = target;
    WeReadReadingSync::adoptCloud(mark);
  } else if (action == reading::SyncAction::Ask) {
    offered_ = mark;
    openAsk_ = {reading::OfferKind::Ask, target, chapterNumber, static_cast<int>(mark.percent)};
  }
}

void WeReadProgressSync::pageShown(const Epub&, const int spine, const uint32_t visibleOffset, const float fraction) {
  const float clamped = std::clamp(fraction, 0.0f, 1.0f);
  const int percent = static_cast<int>(clamped * 100.0f);
  WeReadReadingSync::notePosition(spine, visibleOffset, static_cast<uint32_t>(percent));
  // This device's own place, apart from the cloud's initial-progress.bin.
  if (percent != lastLocalPercent_ && WeReadStore::saveLocalProgress(bookId_, clamped)) lastLocalPercent_ = percent;
}

reading::ProgressOffer WeReadProgressSync::poll(const Epub& epub) {
  if (openAsk_.kind != reading::OfferKind::None) {
    const auto ask = openAsk_;
    openAsk_ = {};
    return ask;
  }
  CloudMark mark;
  reading::SyncVerdict verdict;
  if (!WeReadReadingSync::takeOffer(mark, verdict) || !WeReadReadingSync::offerable(mark)) return {};
  reading::ReaderTarget target;
  int chapterNumber = 0;
  if (!targetFor(bookId_, epub, mark, target, chapterNumber)) {
    LOG_INF("RDSYNC", "Cloud chapter %u not in book %s", mark.chapterUid, bookId_);
    return {};
  }
  auto record = makeUniqueNoThrow<WeReadReadingSync::Ledger>();
  if (!record || !WeReadReadingSync::openRecord(*record)) return {};
  // Native offsets differed but the pages are the same.
  if (samePlace(target, static_cast<int>(record->position.spine), record->position.visibleOffset)) {
    WeReadReadingSync::adoptCloud(mark);
    return {};
  }
  const bool moved = WeReadReadingSync::movedSinceOpen();
  const auto action = reading::syncAction(verdict, true, moved, mark.percent > record->position.percent);
  LOG_INF("RDSYNC", "Cloud offer book=%s verdict=%u moved=%u action=%u", bookId_, unsigned(verdict), unsigned(moved),
          unsigned(action));
  offered_ = mark;
  if (action == reading::SyncAction::Jump)
    return {reading::OfferKind::Jump, target, chapterNumber, static_cast<int>(mark.percent)};
  if (action == reading::SyncAction::Ask)
    return {reading::OfferKind::Ask, target, chapterNumber, static_cast<int>(mark.percent)};
  return {};
}

void WeReadProgressSync::resolve(const bool jumped) {
  if (jumped)
    WeReadReadingSync::adoptCloud(offered_);
  else
    WeReadReadingSync::keepLocal(offered_);
  offered_ = {};
}

void WeReadProgressSync::closed() {
  if (!open_) return;
  open_ = false;
  WeReadReadingSync::end();
}
