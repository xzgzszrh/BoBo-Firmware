#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "reading/ReadingStats.h"

// 阅读统计, a built-in app (reading/ReadingStats.h): the signed-in BoBo
// account's reading time on this device. Two tabs under the header:
//   概览  today / this week / total as thin numerals, the streak and the
//         longest one, daily bars for the last 7 or 30 days (日均 and the
//         days read under them), and the hours of the day read in the last
//         30 days as 24 bars;
//   书籍  the books by time read, a proportional rule under each, a page at a
//         time.
// Black on white, no animation: one FAST refresh per change. Signed out, the
// page says why nothing is counted and offers the BoBo account page. Buttons:
// Left / Right switch tabs, Up / Down (and Confirm) switch 7 / 30 days or turn
// the book pages, Back leaves.
class ReadingStatsActivity final : public Activity {
 public:
  ReadingStatsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool buffersInputDuringRender() const override { return true; }

 private:
  enum class Tab : uint8_t { Overview, Books };
  enum class Action : uint8_t { None, Overview, Books, Week, Month, Prev, Next, SignIn };
  struct Target {
    Rect rect;
    Action action = Action::None;
  };

  void reload();
  void act(Action action);
  void addTarget(const Rect& rect, Action action);
  int contentTop() const;
  int contentBottom() const;
  // Draw passes; each returns the y under what it drew.
  int drawTabs(int y);
  void drawSignedOut(int y);
  void drawOverview(int y);
  int drawTotals(int y);
  int drawDaily(int y, int chartH);
  int drawHours(int y, int chartH);
  void drawBooks(int y);
  void drawFooter();

  std::unique_ptr<readingstats::Detail> data_;
  // API 8: the installed apps whose books may be listed (key "app:..."), and their names.
  std::vector<std::string> appIds_, appNames_;
  std::string appNameOf(const char* key) const;
  Tab tab_ = Tab::Overview;
  bool month_ = false;  // 30 days instead of 7
  int page_ = 0;
  int pages_ = 1;
  std::vector<Target> targets_;
};
