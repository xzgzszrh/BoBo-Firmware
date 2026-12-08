#pragma once
#include "components/ShelfGridGeometry.h"

using WeReadShelfGridLayout = ui::ShelfGridGeometry;
using WeReadShelfItemGeometry = ui::ShelfItemGeometry;
inline auto weReadShelfItemGeometry(const ui::ShelfGridGeometry& g, int slot) { return ui::shelfItemGeometry(g, slot); }
inline auto weReadShelfIndexFromPoint(const ui::ShelfGridGeometry& g, int page, int count, int x, int y) {
  return ui::shelfIndexFromPoint(g, page, count, x, y);
}
