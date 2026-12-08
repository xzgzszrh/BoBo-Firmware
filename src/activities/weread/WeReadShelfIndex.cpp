#include "WeReadShelfIndex.h"

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <algorithm>

namespace {
// Bucket positions are 16-bit; a shelf larger than this is truncated rather
// than silently aliasing records. WeRead's own large-shelf threshold is 500.
constexpr uint32_t kMaxIndexableRecords = 65535;
}  // namespace

bool WeReadShelfIndex::refresh() {
  close();

  uint32_t count = 0;
  if (!WeReadStore::openShelf(file_, count)) {
    LOG_DBG("WRSI", "shelf.bin unavailable");
    return false;
  }
  opened_ = true;
  total_ = count;

  const uint32_t indexable = std::min(count, kMaxIndexableRecords);
  if (indexable < count) LOG_ERR("WRSI", "shelf truncated to %u of %u records", indexable, count);

  // Collected alongside the buckets so the Me tab does not need a second pass
  // over the file.
  std::vector<uint32_t> recentKeys;

  WeReadStore::ShelfRecord record;
  for (uint32_t i = 0; i < indexable; ++i) {
    if (!WeReadStore::readShelfRecord(file_, i, record)) {
      LOG_ERR("WRSI", "shelf record %u unreadable", i);
      continue;
    }
    const auto position = static_cast<uint16_t>(i);
    switch (record.kind) {
      case WeReadStore::BookKind::OfficialAccount:
        officialAccounts_.push_back(position);
        break;
      case WeReadStore::BookKind::Comic:
      case WeReadStore::BookKind::Audio:
        other_.push_back(position);
        break;
      case WeReadStore::BookKind::Ebook:
      case WeReadStore::BookKind::Unknown:
        books_.push_back(position);
        break;
    }

    totalReadingTimeSec_ += record.readingTimeSec;
    if (record.finished) ++finishedCount_;

    if (record.readUpdateTime > 0) {
      recent_.push_back(position);
      recentKeys.push_back(record.readUpdateTime);
    }
  }

  // Sort the recent bucket by readUpdateTime descending. The keys live in a
  // parallel array so the comparator never touches the SD card.
  std::vector<uint32_t> order(recent_.size());
  for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
  std::sort(order.begin(), order.end(),
            [&recentKeys](const uint32_t a, const uint32_t b) { return recentKeys[a] > recentKeys[b]; });
  std::vector<uint16_t> sorted;
  sorted.reserve(std::min<size_t>(order.size(), kRecentLimit));
  for (uint32_t i = 0; i < order.size() && i < kRecentLimit; ++i) sorted.push_back(recent_[order[i]]);
  recent_.swap(sorted);

  LOG_INF("WRSI", "shelf indexed: total=%u books=%u mp=%u other=%u recent=%u readSec=%u", total_,
          static_cast<unsigned>(books_.size()), static_cast<unsigned>(officialAccounts_.size()),
          static_cast<unsigned>(other_.size()), static_cast<unsigned>(recent_.size()), totalReadingTimeSec_);
  return true;
}

void WeReadShelfIndex::close() {
  if (opened_) file_.close();
  opened_ = false;
  books_.clear();
  officialAccounts_.clear();
  other_.clear();
  recent_.clear();
  books_.shrink_to_fit();
  officialAccounts_.shrink_to_fit();
  other_.shrink_to_fit();
  recent_.shrink_to_fit();
  total_ = 0;
  totalReadingTimeSec_ = 0;
  finishedCount_ = 0;
}

const std::vector<uint16_t>* WeReadShelfIndex::bucketFor(const Bucket bucket) const {
  switch (bucket) {
    case Bucket::Books:
      return &books_;
    case Bucket::OfficialAccounts:
      return &officialAccounts_;
    case Bucket::Other:
      return &other_;
    case Bucket::Recent:
      return &recent_;
  }
  return nullptr;
}

uint32_t WeReadShelfIndex::size(const Bucket bucket) const {
  const auto* entries = bucketFor(bucket);
  return entries ? static_cast<uint32_t>(entries->size()) : 0;
}

uint32_t WeReadShelfIndex::recordIndex(const Bucket bucket, const uint32_t position) const {
  const auto* entries = bucketFor(bucket);
  if (!entries || position >= entries->size()) return UINT32_MAX;
  return (*entries)[position];
}

bool WeReadShelfIndex::read(const Bucket bucket, const uint32_t position, WeReadStore::ShelfRecord& out) const {
  if (!opened_) return false;
  const uint32_t index = recordIndex(bucket, position);
  if (index == UINT32_MAX) return false;
  return WeReadStore::readShelfRecord(file_, index, out);
}
