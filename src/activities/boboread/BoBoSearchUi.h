#pragma once

#include "BoBoFlatUi.h"

namespace boboread {
// 搜索 (UI.md 5.3): the large title, the search field, then either 浏览 (the
// card's folders, book transfer, a fresh scan: rows in a card) while there is
// no query, or the books that match it ("找到 3 本", thumbnail rows, "1 / 2").
// Drawing only: the activity hands the snapshot in and gets the targets back.
struct BoBoSearchUi {
  using Box = flat::Box;
  static constexpr int kRows = 4;
  static constexpr int kMaxItems = 8;
  struct Row {
    const freeink::Icon* icon = nullptr;
    const char* label = nullptr;
    const char* value = nullptr;  // SMALL, before the chevron (e.g. 正在整理书库…)
  };
  struct Item {
    const char* title = nullptr;
    const char* author = nullptr;
    const char* status = nullptr;
  };
  struct Page {
    int titleFont = 0;                // boboread::titleFont()
    const char* title = nullptr;      // 搜索
    const char* query = nullptr;      // empty / null: 浏览
    const char* hint = nullptr;       // 书名、作者或文件名
    const char* browseHeading = nullptr;
    Row rows[kRows];
    int rowCount = 0;
    const char* found = nullptr;      // "找到 3 本"
    Item items[kMaxItems];
    int itemCount = 0;
    const char* message = nullptr;    // nothing matches
    const char* pageLabel = nullptr;  // "1 / 2"
    // Button cursor: 0 the field, 1 + i row / item i; -1 none (touch boards).
    int focus = -1;
    bool (*paintCover)(void* user, const Box& cover, int item) = nullptr;
    void* user = nullptr;
    int tabTop = 0;
  };
  struct Hits {
    Box field{}, rows[kRows]{}, items[kMaxItems]{}, pager{};
  };
  // The results list: thumbnail rows under the field and the "找到" line.
  static layout::Library geometry(const GfxRenderer& renderer, int tabTop);
  static Hits draw(const GfxRenderer& renderer, const Page& page);
};
}  // namespace boboread
