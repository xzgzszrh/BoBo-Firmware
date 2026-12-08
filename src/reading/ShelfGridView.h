#pragma once

#include <memory>
#include <string>
#include <vector>

#include "ShelfSource.h"
#include "components/ShelfGridGeometry.h"
#include "components/HomeCoverCache.h"
#include "components/UiContentCache.h"

namespace reading {

// Render caches of one shelf: decoded cover thumbnails of the visible page and
// a snapshot of the drawn content, both PSRAM. A shelf that is revisited often
// (微信读书's tabs) keeps one for the app's lifetime; others per screen.
struct ShelfGridCache {
  std::unique_ptr<HomeCoverCache> covers;
  UiContentCache content;
  int coverPage = -1;  // the page whose covers `covers` holds
  void ensure(GfxRenderer& renderer);
  void release();
};

// The cover grid both reading apps draw: pages of covers with their titles,
// state tags, progress labels, 选择 ticks and the button cursor. Chrome above
// and below it (headings, tab bars, select bars) stays with each app.
class ShelfGridView {
 public:
  ShelfGridView(GfxRenderer& renderer, ShelfGridCache& cache) : renderer_(renderer), cache_(cache) {}

  void setSource(ShelfSource* source) {
    source_ = source;
    preparedPage_ = -1;
  }
  // Grid geometry (ui::CoverService::gridLayout); call before paging or drawing.
  void setLayout(const ui::ShelfGridGeometry& layout) { layout_ = layout; }
  const ui::ShelfGridGeometry& layout() const { return layout_; }

  int perPage() const { return layout_.itemsPerPage > 0 ? layout_.itemsPerPage : 1; }
  int count() const { return source_ ? static_cast<int>(source_->count()) : 0; }
  int pageCount() const;
  int page() const { return page_; }
  int selected() const { return selected_; }
  // Back to the first page (a reloaded list).
  void reset();
  void setPage(int page);
  void setSelected(int index);
  // Moves by whole pages; the selection goes to the page's first item. False at either end.
  bool turnPage(int delta);
  // Button navigation: one item, wrapping; the page follows.
  void step(int delta);
  // The item under (x, y) on the current page, or -1.
  int itemAt(int x, int y) const;

  // Resolves the current page's items once per page (or when forced). True
  // when one of them changed; the content snapshot is invalidated then.
  bool prepare(bool force = false);
  void invalidatePrepared() { preparedPage_ = -1; }

  // `cursor`: draw the button cursor. `checked`: ids ticked in 选择 (null when
  // not selecting). `emptyText`: drawn when the source has no items.
  void draw(bool cursor, const std::vector<std::string>* checked, const char* emptyText) const;

 private:
  static const char* titleAt(const void* context, uint32_t slot);
  void drawTag(const Rect& cover, const ShelfTag& tag) const;
  void drawProgress(const Rect& cover, const char* label) const;
  void drawCheck(const Rect& cover, bool on) const;

  GfxRenderer& renderer_;
  ShelfGridCache& cache_;
  ShelfSource* source_ = nullptr;
  ui::ShelfGridGeometry layout_{};
  int page_ = 0;
  int selected_ = 0;
  int preparedPage_ = -1;
};

}  // namespace reading
