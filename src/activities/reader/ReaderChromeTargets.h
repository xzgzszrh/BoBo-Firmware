#pragma once

#include <cstdint>

#include "activities/boboread/BoBoFlatLayout.h"

// What the reader's Books chrome (ReaderChromeUi: the round-button toolbar,
// 主题与设置 and 自定义主题) draws and can be tapped, as plain boxes: the
// drawing code fills it, ReaderToolbarUi::route() maps a touch on it to the
// reader's events. No renderer here, so the FreeInkUI host test can use it.
namespace readerchrome {

using Box = boboread::layout::Box;

enum class Hit : uint8_t {
  None,
  // The toolbar (S5).
  Page,      // the page between the bands: close the chrome
  Close,     // ✕: leave the book
  Bookmark,  // this page's bookmark
  Contents,  // 目录
  More,      // ⋯: the action sheet
  Track,     // the progress track: a position along the book
  // 主题与设置.
  SheetClose,  // ✕ / the page above the sheet
  Smaller,     // 小 A
  Larger,      // 大 A
  Light,       // 前光 on / off
  Night,       // 夜间 on / off
  Rotate,      // boards without a front light: the left half of the switch capsule
  Brightness,  // the brightness track: a position
  Preset,      // index = the theme (0..5: 原始 安静 粗体 自定义一..三); a hold edits a slot
  Custom,      // 自定义: the custom sheet
  MoreMenu,    // 更多: the 更多 card
  // 自定义 / editing a slot (the same sheet).
  CustomBack,     // ‹ (自定义) / ✕ (a slot: drop the edits)
  CustomAction,   // 存为… (自定义) / 完成 (a slot)
  CustomRestore,  // 还原 (自定义)
  CustomName,     // the slot's name: rename
  CustomTab,      // index = 文字 排版 灯光 翻页
  RowMinus,       // index = row
  RowPlus,
  RowTrack,       // a position along a row's track (亮度, 色温)
  RowToggle,      // a switch row
  RowOpen,        // a row with a chevron (字体, 翻页手势)
  RowSegment,     // index = row * 8 + segment
  // 目录 card.
  TocClose,      // ✕ / the page above the card
  TocTab,        // index = 章节 书签 笔记
  TocRow,        // index = the row on this screen; a hold opens its menu (书签)
  TocAdd,        // 为当前页添加书签
  TocEdit,       // 编辑 / 完成
  TocSelectAll,  // 全选 (editing)
  TocDelete,     // 删除 N 个书签 (editing)
  TocPage,       // index = -1 / +1: the list's previous / next screen
  TocTrack,      // the footer's progress track: a position along the book
  TocJump,       // 跳转: the percent card
  // A held row's menu, the percent card and the confirm card.
  MenuItem,     // index = the item
  MenuDismiss,  // the frosted rest
  JumpKey,      // index = 0..9 the digits, 10 清空, 11 ⌫
  JumpMinus,
  JumpPlus,
  JumpTrack,
  JumpCancel,
  JumpGo,
  AlertButton,  // index = the button
  // 更多 card.
  MoreBack,   // ‹ back to 主题与设置
  MoreClose,  // ✕ / the page above the card
  MoreTile,   // index = the tile
  MoreRow,    // index = the row
};

struct Target {
  Hit hit = Hit::None;
  int8_t index = 0;
  int8_t row = -1;  // the button cursor's row (top to bottom); -1: not on the cursor's path
  Box box{};
};

struct Targets {
  static constexpr int kMax = 40;
  Target t[kMax];
  int count = 0;
  void clear() { count = 0; }
  void add(const Hit hit, const int index, const Box& box, const int row = -1) {
    if (count < kMax && box.w > 0 && box.h > 0)
      t[count++] = Target{hit, static_cast<int8_t>(index), static_cast<int8_t>(row), box};
  }
  // The button cursor (E39P1 has no touch): a target on it, `dir` steps on.
  // Across (byRow false): the next / previous target with a row, in drawing
  // order, wrapping. Down / up (byRow true): the nearest target, by its centre,
  // of the next / previous row, wrapping. -1 (none yet) goes to the first / last.
  int stepFocus(const int current, const int dir, const bool byRow) const {
    const bool valid = current >= 0 && current < count && t[current].row >= 0;
    if (!valid || !byRow) {
      for (int n = 1; n <= count; ++n) {
        const int i = valid ? ((current + dir * n) % count + count) % count : (dir > 0 ? n - 1 : count - n);
        if (t[i].row >= 0) return i;
      }
      return -1;
    }
    const int row = t[current].row;
    int nextRow = -1;
    for (int pass = 0; pass < 2 && nextRow < 0; ++pass) {
      for (int i = 0; i < count; ++i) {
        const int r = t[i].row;
        if (r < 0) continue;
        // First pass: the nearest row past this one; second: wrap to the far end.
        // Either way down takes the lowest row number found, up the highest.
        const bool ahead = pass == 0 ? (dir > 0 ? r > row : r < row) : r != row;
        const bool better = nextRow < 0 || (dir > 0) == (r < nextRow);
        if (ahead && better) nextRow = r;
      }
    }
    if (nextRow < 0) return current;
    int best = -1;
    for (int i = 0; i < count; ++i) {
      if (t[i].row != nextRow) continue;
      const int dx = t[i].box.cx() - t[current].box.cx();
      if (best < 0 || dx * dx < (t[best].box.cx() - t[current].box.cx()) * (t[best].box.cx() - t[current].box.cx()))
        best = i;
    }
    return best;
  }
  // The topmost target under (x, y) (added last), -1 for none.
  int at(const int x, const int y) const {
    for (int i = count - 1; i >= 0; --i)
      if (t[i].box.contains(x, y)) return i;
    return -1;
  }
  int find(const Hit hit, const int index = 0) const {
    for (int i = 0; i < count; ++i)
      if (t[i].hit == hit && t[i].index == index) return i;
    return -1;
  }
  // Permille of x along a target's box (a track).
  static int permille(const Box& b, const int x) {
    if (b.w <= 1) return 0;
    const int p = (x - b.x) * 1000 / (b.w - 1);
    return p < 0 ? 0 : p > 1000 ? 1000 : p;
  }
};

// Band / sheet edges, measured once on a clean page (they end in a gap between text lines).
struct Edges {
  int top = 0, bottom = 0, sheet = -1;
};

}  // namespace readerchrome
