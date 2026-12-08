#pragma once

#include <cstdint>

// Horizontal paging through a tabbed list (the store's 精选 / 分类 / 更新 / 我的 / 导入):
// a step turns the current tab's pages first and only past its first or last
// page moves to the neighbouring tab. Tabs wrap like the tab strip; a backward
// step into a tab lands on its last page, so paging back and forth retraces itself.
namespace storepaging {

struct Target {
  enum class Kind : uint8_t { None, Page, Tab };
  Kind kind = Kind::None;
  int value = 0;            // the page (Kind::Page) or the tab (Kind::Tab)
  bool toLastPage = false;  // Kind::Tab: open the tab on its last page
};

constexpr Target step(const int tab, const int page, const int pageCount, const int tabCount, const int direction) {
  if (direction == 0) return {};
  if (direction > 0 && page + 1 < pageCount) return {Target::Kind::Page, page + 1, false};
  if (direction < 0 && page > 0) return {Target::Kind::Page, page - 1, false};
  if (tabCount <= 1) return {};
  const int next = ((tab + (direction > 0 ? 1 : -1)) % tabCount + tabCount) % tabCount;
  return {Target::Kind::Tab, next, direction < 0};
}

}  // namespace storepaging
