#pragma once

#include <WeReadStore.h>

#include <vector>

#include "WeReadShelfIndex.h"
#include "reading/ShelfSource.h"

// The 微信读书 shelf (shelf.bin's ebooks, most recently read first) as a
// reading::ShelfSource. Only compact display data stays in RAM; full records
// are read for the visible page or the tapped book. The list outlives the
// screen (retain()) until the app closes (releaseRetained()).
class WeReadShelfSource final : public reading::ShelfSource {
 public:
  size_t count() const override { return items_.size(); }
  const reading::ShelfItem* item(size_t index) const override {
    return index < items_.size() ? &items_[index] : nullptr;
  }
  // True when the list was rebuilt from shelf.bin (not when a retained list was restored).
  bool refresh() override;
  bool prepare(size_t first, size_t last) override;
  std::unique_ptr<Activity> open(size_t index, GfxRenderer& renderer, MappedInputManager& input) override;
  std::unique_ptr<Activity> details(size_t index, GfxRenderer& renderer, MappedInputManager& input) override;
  uint32_t capabilities() const override {
    return reading::kShelfCanRefresh | reading::kShelfCanSelect | reading::kShelfCanDetails;
  }
  bool tag(const reading::ShelfItem& item, reading::ShelfTag& out) const override;

  const std::vector<reading::ShelfItem>& items() const { return items_; }
  bool loaded() const { return loaded_; }
  // A sync may be writing covers: prepare() must not rebuild them meanwhile.
  void setSyncing(bool syncing) { syncing_ = syncing; }
  WeReadShelfIndex& shelfIndex() { return shelfIndex_; }
  void close() { shelfIndex_.close(); }
  // Keeps the list for the next visit.
  void retain();

  static void markDirty();
  static bool dirty();
  static void releaseRetained();

 private:
  std::unique_ptr<Activity> bookPage(size_t index, GfxRenderer& renderer, MappedInputManager& input, bool readNow);

  std::vector<reading::ShelfItem> items_;
  WeReadShelfIndex shelfIndex_;
  bool loaded_ = false;
  bool syncing_ = false;
};
