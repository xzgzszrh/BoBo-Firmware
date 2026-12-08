#pragma once

#include "BoBoFlatUi.h"

namespace boboread {
// 书籍详情 (detail-r3), a pushed page without the tab bar: back and more
// optically aligned to the margins, the cover with title, author and up to
// three meta lines, the progress line and bar, a black stadium 继续阅读, the
// icon row 目录 / 笔记 / 加入书架 / 删除, then the description. Drawing only.
struct BoBoDetailUi {
  using Box = flat::Box;
  static constexpr int kActions = 4;
  // Button cursor positions (button boards).
  enum Focus { FocusBack = 0, FocusMore = 1, FocusRead = 2, FocusFirstAction = 3 };
  static constexpr int kFocusCount = FocusFirstAction + kActions;
  struct Page {
    const char* title = nullptr;
    const char* author = nullptr;
    const char* meta[3]{};          // "EPUB · 12.3 MB", "共 20 章", "11月3日 加入"; null = none
    const char* progress = nullptr;  // "已读 35%  ·  第 2 章 …"
    int permille = 0;
    const char* button = nullptr;       // 继续阅读 / 开始阅读
    const char* description = nullptr;  // null or empty: no paragraph
    int focus = -1;
    bool (*paintCover)(void* user, const Box& cover) = nullptr;
    void* user = nullptr;
    const char* missing = nullptr;  // the book is gone: only this line
  };
  struct Hits {
    Box back{}, more{}, read{}, actions[kActions]{};
  };
  static Hits draw(const GfxRenderer& renderer, const Page& page);
};
}  // namespace boboread
