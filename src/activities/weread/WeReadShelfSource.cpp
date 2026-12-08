#include "WeReadShelfSource.h"

#include <bobo/storage.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <Memory.h>

#include <algorithm>
#include <atomic>
#include <cstdio>

#include "WeReadBackground.h"
#include "WeReadBookActivity.h"
#include "WeReadCoverUi.h"
#include "WeReadDownloads.h"
#include "activities/reader/WeReadStreamer.h"

namespace {
bool s_loaded = false;
std::atomic<bool> s_dirty{true};
std::vector<reading::ShelfItem> s_retained;

// Reads `item`'s shelf record by bookId. A sync, re-sort or promotion can
// rewrite shelf.bin after this list was built (a cancelled sync's worker still
// finishes its current step), so sourceIndex is only trusted when the record
// it points at is still the same book; otherwise the file is searched and the
// list is marked for a rebuild in the new order.
bool readItemRecord(bobo::storage::File& shelf, const uint32_t count, reading::ShelfItem& item, WeReadStore::ShelfRecord& record) {
  if (item.sourceIndex < count && WeReadStore::readShelfRecord(shelf, item.sourceIndex, record) &&
      item.id == record.bookId)
    return true;
  s_dirty = true;
  for (uint32_t i = 0; i < count; ++i) {
    if (!WeReadStore::readShelfRecord(shelf, i, record)) return false;
    if (item.id != record.bookId) continue;
    item.sourceIndex = i;
    return true;
  }
  return false;
}
}  // namespace

void WeReadShelfSource::markDirty() { s_dirty = true; }
bool WeReadShelfSource::dirty() { return s_dirty.load(); }

void WeReadShelfSource::releaseRetained() {
  s_retained.clear();
  s_retained.shrink_to_fit();
  s_loaded = false;
  s_dirty = true;
}

void WeReadShelfSource::retain() {
  s_retained = std::move(items_);
  items_.clear();
  loaded_ = false;
}

bool WeReadShelfSource::refresh() {
  if (loaded_ && !s_dirty) return false;
  if (s_loaded && !s_dirty) {
    items_ = std::move(s_retained);
    s_retained.clear();
    loaded_ = true;
    return false;
  }
  items_.clear();
  shelfIndex_.refresh();
  const uint32_t count = shelfIndex_.size(WeReadShelfIndex::Bucket::Books);
  items_.reserve(count);
  auto record = makeUniqueNoThrow<WeReadStore::ShelfRecord>();
  if (!record) {
    LOG_ERR("SHLF", "OOM: shelf record");
    return true;
  }
  for (uint32_t i = 0; i < count; ++i) {
    if (!shelfIndex_.read(WeReadShelfIndex::Bucket::Books, i, *record)) continue;
    reading::ShelfItem item;
    item.id = record->bookId;
    item.title = record->title;
    item.sourceIndex = shelfIndex_.recordIndex(WeReadShelfIndex::Bucket::Books, i);
    item.lastReadAt = record->readUpdateTime;
    item.progressPerMille = record->progressPerMille;
    item.flags = reading::kShelfCloudProgress;
    items_.push_back(std::move(item));
  }
  // shelf.bin is only recency-sorted once a sync reaches its organize step; a
  // cancelled or failed sync leaves it in server order. Sorting here gives the
  // same order either way: ties keep file order, which both cases share.
  const auto newerFirst = [](const reading::ShelfItem& a, const reading::ShelfItem& b) {
    return a.lastReadAt > b.lastReadAt;
  };
  if (!std::is_sorted(items_.begin(), items_.end(), newerFirst))
    std::stable_sort(items_.begin(), items_.end(), newerFirst);
  s_loaded = loaded_ = true;
  s_dirty = false;
  return true;
}

bool WeReadShelfSource::prepare(const size_t first, const size_t last) {
  // A thumbnail missing at the current size is rebuilt from the retained
  // source, unless a background writer may be producing it right now.
  const bool canRestoreCovers = !syncing_ && !WeReadBackground::instance().busy();
  bobo::storage::File shelf;
  uint32_t count = 0;
  WeReadStore::openShelf(shelf, count);
  auto record = makeUniqueNoThrow<WeReadStore::ShelfRecord>();
  bool changed = false;
  // Each card lookup below walks /.bobo/weread/<book>/ (~10 ms, nine books a page),
  // so what a kept item already resolved is not looked up again: a current-size cover
  // stays, a downloaded book stays downloaded (a download or a removal marks the list
  // dirty, and the rebuilt list resolves afresh). Only the local progress is re-read.
  for (size_t i = first; i < std::min(last, items_.size()); ++i) {
    auto& book = items_[i];
    const auto previousProgress = book.progressPerMille;
    const auto previousFlags = book.flags;
    const std::string previousCover = book.coverBmpPath;
    if (record && shelf && readItemRecord(shelf, count, book, *record)) {
      const std::string bookDir = WeReadStore::bookDirectory(book.id.c_str());
      const std::string cover = WeReadStore::coverPath(bookDir);
      if (book.coverBmpPath != cover) {
        if (bobo::storage::exists(cover.c_str())) {
          book.coverBmpPath = cover;
        } else {
          if (canRestoreCovers) WeReadCoverUi::restoreCoverFromSource(bookDir);
          book.coverBmpPath = WeReadCoverUi::cachedCoverPath(bookDir);
        }
      }
      const bool downloaded =
          (book.flags & reading::kShelfDownloaded) || WeReadStore::isBookComplete(book.id.c_str());
      const bool caching = !downloaded && WeReadStreamer::wholeBookPlanned(book.id.c_str());
      // The further of this device's place and the cloud's, labelled by whose it is.
      const uint32_t cloud = record->progressPerMille;
      float fraction = 0;
      const uint32_t local = WeReadStore::loadLocalProgress(book.id.c_str(), fraction)
                                 ? static_cast<uint32_t>(std::clamp(fraction, 0.0f, 1.0f) * 1000)
                                 : 0;
      book.progressPerMille = std::max(local, cloud);
      book.flags = (downloaded ? reading::kShelfDownloaded : 0) | (caching ? reading::kShelfCaching : 0) |
                   (cloud > local ? reading::kShelfCloudProgress : 0);
    }
    changed |= previousProgress != book.progressPerMille || previousFlags != book.flags ||
               previousCover != book.coverBmpPath;
  }
  return changed;
}

bool WeReadShelfSource::tag(const reading::ShelfItem& book, reading::ShelfTag& out) const {
  const auto download = WeReadDownloads::status(book.id.c_str());
  out.solid = false;
  if (book.flags & reading::kShelfDownloaded) {
    snprintf(out.label, sizeof(out.label), "%s", tr(STR_WRUI_TAG_DOWNLOADED));
    out.solid = true;
  } else if (download.state == WeReadDownloads::State::Downloading) {
    snprintf(out.label, sizeof(out.label), tr(STR_WRUI_TAG_DOWNLOADING_FMT), static_cast<unsigned>(download.percent));
    out.solid = true;
  } else if (download.state == WeReadDownloads::State::Queued) {
    snprintf(out.label, sizeof(out.label), "%s", tr(STR_WRUI_TAG_QUEUED));
  } else if (download.state == WeReadDownloads::State::Failed) {
    snprintf(out.label, sizeof(out.label), "%s", tr(STR_WRUI_TAG_FAILED));
  } else if (download.state == WeReadDownloads::State::NeedsPurchase) {
    snprintf(out.label, sizeof(out.label), "%s", tr(STR_WRK_TAG_PAID));
  } else if (book.flags & reading::kShelfCaching) {
    snprintf(out.label, sizeof(out.label), "%s", tr(STR_WRUI_TAG_CACHING));
  } else {
    return false;
  }
  return true;
}

std::unique_ptr<Activity> WeReadShelfSource::bookPage(const size_t index, GfxRenderer& renderer,
                                                      MappedInputManager& input, const bool readNow) {
  if (index >= items_.size()) return nullptr;
  bobo::storage::File shelf;
  uint32_t count = 0;
  auto record = makeUniqueNoThrow<WeReadStore::ShelfRecord>();
  // Resolved by bookId: the tapped cover is what opens, even if shelf.bin was
  // reordered since this page was drawn.
  if (!record || !WeReadStore::openShelf(shelf, count) || !readItemRecord(shelf, count, items_[index], *record))
    return nullptr;
  auto activity = makeUniqueNoThrow<WeReadBookActivity>(renderer, input, *record);
  if (activity && readNow) activity->readOnEnter();
  return activity;
}

std::unique_ptr<Activity> WeReadShelfSource::open(const size_t index, GfxRenderer& renderer,
                                                  MappedInputManager& input) {
  if (index >= items_.size()) return nullptr;
  const std::string reader = WeReadStore::bookDirectory(items_[index].id.c_str()) + "/reader.bobo";
  bobo::storage::File file = bobo::storage::open(reader.c_str());
  const bool opened = file && file.fileSize() > 16;
  if (file) file.close();
  if (opened) {
    activityManager.goToReader(reader, false, ActivityManager::ReaderEntry::Open, items_[index].title.c_str());
    return nullptr;
  }
  // Never opened on this device: its page fetches the first chapter, then reads.
  return bookPage(index, renderer, input, /*readNow=*/true);
}

std::unique_ptr<Activity> WeReadShelfSource::details(const size_t index, GfxRenderer& renderer,
                                                     MappedInputManager& input) {
  return bookPage(index, renderer, input, /*readNow=*/false);
}
