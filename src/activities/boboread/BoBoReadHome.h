#pragma once

#include <cstdint>

#include "BoBoFlatLayout.h"

// 主页's targets (UI.md 5.1): the page draws one screen of its block flow and
// lists what can be tapped on it, in reading order; the same list is the
// button cursor's sequence (Up / Down walk it and cross into the next or the
// previous screen at its ends). Pure: tested on the host.
namespace boboread::home {

enum class Target : uint8_t {
  None,
  Settings,       // the title row's 设置 button
  GoalRing,       // the title row's mini ring: the daily goal
  Hero,           // 继续阅读's card: open the book
  HeroMore,       // its "…": the book's menu
  Shelf,          // no book in progress: 去书库
  RecentHeading,  // 之前读过 ›: 书库, most recent first
  Recent,         // a 之前读过 card (index = book)
  RecentMore,     // its "…"
  RecentNext,     // the next card peeking in at the right edge
  Goal,           // the gauge's "（目标 10 分钟）": the daily goal
  SignIn,         // signed out: 去登录
  Pill,           // the black 继续阅读 button
  Streak,         // the streak lines: 阅读统计
  Year,           // a book read this year (index = slot)
  YearGoal,       // "今年读完 2 本 · 目标 3 本": the yearly goal
  Week,           // 本周 / 查看阅读统计
  EmptyWifi,      // an empty library's ways in
  EmptyUsb,
  EmptyBrowse,
};

struct Hit {
  Target target = Target::None;
  int8_t index = 0;
  layout::Box box{};
};

inline constexpr int kMaxHits = 24;
// Cover slots of HomeCoverCache: the hero, six 之前读过 books, three of this year.
inline constexpr int kRecent = 6;
inline constexpr int kYearSlots = 3;
inline constexpr int kHeroSlot = 0;
inline constexpr int kRecentSlot = 1;
inline constexpr int kYearSlot = kRecentSlot + kRecent;
inline constexpr int kCoverSlots = kYearSlot + kYearSlots;

struct Hits {
  Hit hit[kMaxHits];
  int count = 0;
  int screens = 1;  // the flow's screens
  int screen = 0;   // the one drawn
  void add(const Target target, const int index, const layout::Box& box) {
    if (count < kMaxHits && box.w > 0 && box.h > 0)
      hit[count++] = Hit{target, static_cast<int8_t>(index), box};
  }
  // The topmost target under (x, y), -1 for none. Later targets drawn on top
  // of earlier ones (a card's "…") come first.
  int at(const int x, const int y) const {
    for (int i = count - 1; i >= 0; --i)
      if (hit[i].box.contains(x, y)) return i;
    return -1;
  }
  int find(const Target target, const int index = 0) const {
    for (int i = 0; i < count; ++i)
      if (hit[i].target == target && hit[i].index == index) return i;
    return -1;
  }
};

// The button cursor (a hit index) one step on: -1 means "the previous screen's
// last target", count "the next screen's first". The title row's buttons are
// skipped below the first screen's top (they repeat on every screen).
inline int step(const Hits& hits, const int focus, const int delta) {
  const int next = focus + delta;
  if (next < 0) return hits.screen > 0 ? -1 : 0;
  if (next >= hits.count) return hits.screen + 1 < hits.screens ? hits.count : hits.count - 1;
  return next;
}

}  // namespace boboread::home
