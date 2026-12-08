#pragma once

#include "BoBoFlatUi.h"

namespace boboread {
// 书库 (UI.md 5.2, the Apple Books library on e-ink): the large title with
// "14 本 · 在读" on its baseline and two round buttons, 排序 (sort and filter)
// and "…" (view, 浏览, rescan, 设置); then a page of covers (3 x 2 on the S3
// screens, 4 x 3 on the Plus) each with a caption ("35%" and "…") and a 新
// tag on books that arrived and were never opened, or of book rows (thumbnail,
// title, author, status) in the list view; "‹ 1 / 3 ›" under them. Drawing only.
struct BoBoLibraryUi {
  using Box = flat::Box;
  static constexpr int kMaxItems = 12;  // HomeCoverCache::MAX_COVERS
  struct Row {
    const char* title = nullptr;
    const char* author = nullptr;
    const char* status = nullptr;   // list rows: "35% · 今天"
    const char* caption = nullptr;  // under a cover: "35%", "未读", "读完"
    bool isNew = false;
  };
  struct Page {
    int titleFont = 0;
    const char* heading = nullptr;  // 书库
    const char* count = nullptr;    // "14 本 · 在读"
    const char* newLabel = nullptr; // 新
    bool grid = true;               // covers instead of rows
    int items = 0;                  // on this page
    Row rows[kMaxItems];
    int focus = -1;                   // button cursor: -3 sort, -2 more, 0.. item; -1 none
    const char* pageLabel = nullptr;  // "1 / 2"; null for a single page
    bool hasPrev = false, hasNext = false;
    const char* message = nullptr;    // instead of the books (scanning, nothing matches)
    const char* messageHint = nullptr;
    // Art of item i of the page; false = draw the no-art cover.
    bool (*paintCover)(void* user, const Box& cover, int item) = nullptr;
    void* user = nullptr;
    int tabTop = 0;
  };
  static constexpr int kFocusSort = -3;
  static constexpr int kFocusMore = -2;
  struct Hits {
    Box sort{}, more{}, items[kMaxItems]{}, itemMore[kMaxItems]{}, pager{};
  };
  // Geometry: the cover grid (layout::libraryGrid) or the list rows under the title row.
  static layout::Library geometry(const GfxRenderer& renderer, bool grid, int tabTop);
  static Hits draw(const GfxRenderer& renderer, const Page& page);
};
}  // namespace boboread
