#pragma once

#include <algorithm>

#include "components/themes/BaseTheme.h"

namespace ui {
// One shelf page. Slots sit at fixed positions (gaps spread evenly on both
// axes), so a short last page keeps the covers where a full page draws them.
struct ShelfGridGeometry {
  int columns = 1;
  int rows = 1;
  int itemsPerPage = 1;
  int coverWidth = 1;
  int coverHeight = 1;
  int itemHeight = 1;  // cover + title gap + caption
  int columnGap = 0;
  int rowGap = 0;
  int titleGap = 0;
  int availableX = 0;
  int availableWidth = 1;
  int top = 0;
};

struct ShelfItemGeometry {
  Rect cover;
  Rect hit;
};

// `slot` is the position within the page, 0 .. itemsPerPage - 1.
inline ShelfItemGeometry shelfItemGeometry(const ShelfGridGeometry& layout, const int slot) {
  if (layout.columns <= 0 || slot < 0 || slot >= layout.itemsPerPage) return {Rect{}, Rect{}};
  const int row = slot / layout.columns;
  const int column = slot % layout.columns;
  const int coverX = layout.availableX + layout.columnGap + column * (layout.coverWidth + layout.columnGap);
  const int coverY = layout.top + layout.rowGap + row * (layout.itemHeight + layout.rowGap);
  // Hit cells split the gaps between neighbours, so the grid has no dead taps.
  return {Rect{coverX, coverY, layout.coverWidth, layout.coverHeight},
          Rect{coverX - layout.columnGap / 2, coverY - layout.rowGap / 2, layout.coverWidth + layout.columnGap,
               layout.itemHeight + layout.rowGap}};
}

// Index of the book under (x, y) on the page that starts at `pageStart`, or -1.
inline int shelfIndexFromPoint(const ShelfGridGeometry& layout, const int pageStart, const int itemCount,
                                     const int x, const int y) {
  const int pageEnd = std::min(pageStart + layout.itemsPerPage, itemCount);
  for (int index = std::max(0, pageStart); index < pageEnd; ++index) {
    const Rect hit = shelfItemGeometry(layout, index - pageStart).hit;
    if (x >= hit.x && x < hit.x + hit.width && y >= hit.y && y < hit.y + hit.height) return index;
  }
  return -1;
}

}  // namespace ui
