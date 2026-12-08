#pragma once

#include "BoBoFlatUi.h"
#include "BoBoReadHome.h"

namespace boboread {
// 主页 (UI.md 5.1, the Apple Books home on e-ink): the large title with the
// mini goal ring and 设置; then a flow of blocks cut into screens (no scroll):
// 继续阅读's card, 之前读过 (one card and the next peeking in), 阅读目标 (the
// half-ring gauge), the black 继续阅读 button, the week's dots, the streak,
// 今年读过的图书 and the week's total. An empty library gets its ways in.
// Drawing only: the activity hands a snapshot in and gets the screen's
// targets back (BoBoReadHome.h).
struct BoBoHomeUi {
  using Box = flat::Box;
  enum class GoalState : uint8_t { Counting, SignedOut, NoClock };
  struct Book {
    const char* title = nullptr;
    const char* author = nullptr;
    const char* status = nullptr;  // "35% · 剩余约 3 小时", "已读完"
  };
  struct Page {
    int titleFont = 0;
    const char* title = nullptr;  // 主页
    int screen = 0;               // the screen to draw (clamped)
    home::Target focus = home::Target::None;  // button cursor; None on touch boards
    int focusIndex = 0;
    // The title row's mini ring: today's minutes in it.
    int todayPermille = 0;
    const char* todayMinutes = nullptr;  // "16"; null while nothing counts
    // 继续阅读.
    const char* continueHeading = nullptr;
    Book hero;                           // title null: nothing in progress
    const char* chapter = nullptr;
    const char* noCurrent = nullptr;     // 还没有在读的书
    const char* openShelf = nullptr;     // 去书库
    // 之前读过.
    const char* recentHeading = nullptr;
    Book recent[home::kRecent];
    int recentCount = 0;
    int carousel = 0;  // the first card shown
    // 阅读目标.
    const char* goalHeading = nullptr;
    const char* goalDesc = nullptr;
    GoalState goalState = GoalState::Counting;
    const char* goalToday = nullptr;     // 今日阅读进度
    const char* goalClock = nullptr;     // "0:16"
    const char* goalLine = nullptr;      // （目标 10 分钟）
    int goalPermille = 0;
    const char* signedOut = nullptr;     // 登录 BoBo 账号后开始记录
    const char* signIn = nullptr;        // 去登录
    const char* noClock = nullptr;       // 时间未同步…
    // The second screen.
    const char* pill1 = nullptr;         // 继续阅读 / 去书库
    const char* pill2 = nullptr;         // the book's title
    bool showWeek = false;               // signed in with a trusted clock
    const char* weekLabels[7]{};
    goal::Dot week[7]{};
    const char* streak1 = nullptr;       // 连续读了 4 天 / 开启连续阅读新记录
    const char* streak2 = nullptr;       // 你的记录是 9 天。
    const char* yearHeading = nullptr;   // 今年读过的图书
    Book year[home::kYearSlots];
    int yearCount = 0;                   // covers in the slots
    const char* yearLine = nullptr;      // 今年读完 2 本 · 目标 3 本
    const char* weekLine = nullptr;      // 本周 2 小时 15 分 · 累计 32 小时
    const char* statsLine = nullptr;     // 查看阅读统计
    // An empty library.
    bool emptyShelf = false;
    const char* emptyTitle = nullptr;
    const char* emptyHint = nullptr;
    const char* emptyActions[3]{};
    home::Target emptyTargets[3]{};
    int emptyCount = 0;
    // Paints a cover's art (slot: home::kHeroSlot / kRecentSlot + i / kYearSlot + i); false = no art.
    bool (*paintCover)(void* user, const Box& cover, int slot) = nullptr;
    void* user = nullptr;
    int tabTop = 0;  // the tab bar's top edge: the page ends above it
  };
  static home::Hits draw(const GfxRenderer& renderer, const Page& page);
};
}  // namespace boboread
