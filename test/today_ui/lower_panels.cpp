// Render each lower module in isolation: on the composed page the footer can mask stray ink.
#include <cassert>
#include <cstdio>

#include <Utf8.h>
#include "CrossPointSettings.h"
#include "fontIds.h"
#include "HostRenderer.h"
#include "apps/RecentApps.h"
#include "components/AppIconUi.h"
#include "components/BraunKeys.h"
#include "planner/Planner.h"
#include "util/TimeUtils.h"
#include <bobo/time.h>

#define private public
#include "components/TodayHomeUi.h"
#undef private

namespace {
using Kind = TodayHomeUi::HitKind;
using Settings = CrossPointSettings;
using Phase = pomodoro::Phase;
}

// No SD/network; exercise the same disc and label as an app with no custom icon.
#ifdef TODAY_LOWER_STANDALONE
uint32_t TimeUtils::getCurrentValidTimestamp() { return 0; }
bool TimeUtils::getLocalDateTime(uint32_t, std::tm&) { return false; }
#endif
unsigned long bobo::time::millis() { return 0; }
pomodoro::Snapshot pomodoro::snapshot() {
  Snapshot p;
  p.length = p.remaining = 25 * 60;
  p.today = 3;
  return p;
}
apps::Registry& apps::registry() { static Registry registry; return registry; }
const apps::AppInfo* apps::Registry::find(const std::string&) { return nullptr; }
bool apps::recent::at(size_t, char (&)[kIdCap]) { return false; }
bool appicon::loadIcon(const std::string&, int, Bitmap&) { return false; }
int appicon::drawKey(const GfxRenderer& r, const apps::AppInfo& app, const Bitmap*, int cx, int cy, int d,
                     int width, bool focused) {
  auto* p = reinterpret_cast<const unsigned char*>(app.name.c_str());
  std::string letter;
  utf8AppendCodepoint(utf8NextCodepoint(&p), letter);
  ui::keys::Face face;
  face.text = letter.c_str();
  face.textFont = UI_12_FONT_ID;
  return ui::keys::roundKey(r, cx, cy, d, face, app.name.c_str(), width, focused);
}

namespace {
void exercise(const char* previewDir) {
  HostPanel panel;
  TodayHomeUi home(panel.renderer);
  home.setLower(Settings::TODAY_LOWER_SCHEDULE);
  home.layout();
  const Rect schedule = home.focusSlot();
  const int divider = schedule.y + schedule.height, footer = home.footerRule_;
  assert(schedule.height > 0 && footer > divider);

  for (bool full : {false, true}) {
    home.setPlan(full ? TodayHomeUi::Plan::Ready : TodayHomeUi::Plan::SignedOut);
    home.today().valid = full;
    if (full) {
      home.today().heat.valid = true;
      home.today().heat.slotMinutes = 15;
      home.today().heat.slotCount = 96;
      home.today().heat.nowSlot = 61;
      for (int i = 34; i < 61; ++i) home.today().heat.slots[i] = (i / 5) % 3;
      home.today().day = "2026-10-27";
      home.today().greeting = "下午好";
      home.today().clock = "15:12";
      home.today().tasks = 5;
      home.today().capsulesToday = 2;
      for (const char* title : {"写周报", "整理下星期三之前需要交付的书稿目录和参考文献", "回复老师的邮件", "取快递", "订票"}) {
        planner::Row row;
        row.id = std::to_string(home.today().taskRows.size());
        row.title = title;
        row.meta = "计划 · 今天";
        home.today().taskRows.push_back(row);
      }
      std::vector<HomeBook> shelf;
      for (const char* title : {"置身事内", "长安的荔枝", "额尔古纳河右岸", "人类简史：从动物到上帝", "小王子"}) {
        HomeBook b;
        b.title = title;
        b.progress = 62 - static_cast<int>(shelf.size()) * 11;
        shelf.push_back(b);
      }
      shelf[0].author = "兰小欢";
      home.setBooks(std::move(shelf));
    }
    for (int mode = 0; mode < Settings::TODAY_LOWER_COUNT; ++mode) {
      home.setLower(mode);
      if (full && mode == Settings::TODAY_LOWER_APPS) {
        for (const char* name : {"日记", "微信读书", "传书", "天气", "番茄钟", "胶囊仓", "我的阅读统计", "词典"}) {
          TodayHomeUi::RecentApp entry;
          entry.app.id = std::to_string(home.apps_.size());
          entry.app.name = name;
          home.apps_.push_back(entry);
        }
      }
      if (previewDir) {
        if (full) {
          static const char* const names[] = {"schedule", "apps", "books", "pomodoro"};
          home.draw();
          panel.writePng(std::string(previewDir) + "/home-" + names[mode] + ".png");
          std::printf("%s: focus=%d px\n", names[mode], home.focusSlot().height);
        }
        continue;
      }
      home.layout();
      assert(home.focusSlot().y == schedule.y && home.focusSlot().height == schedule.height);
      assert(home.inFocusSlot(0, divider - 1) && !home.inFocusSlot(0, divider));
      assert(home.inLowerArea(0, divider) && home.inLowerArea(0, footer - 1) && !home.inLowerArea(0, footer));
      for (Phase phase : {Phase::Idle, Phase::Focus, Phase::Paused}) {
        home.pomo_.phase = phase;
        home.pomo_.length = 1500;
        home.pomo_.remaining = 630;
        home.pomo_.today = 12;
        home.targets_.clear();
        home.stops_.clear();
        home.pomoRectCount_ = 0;
        panel.renderer.clearScreen();
        home.drawLower(0);
        assert(panel.inkIn(0, 0, panel.width(), divider) == 0);
        assert(panel.inkIn(0, footer, panel.width(), panel.height() - footer) == 0);
        auto inside = [&](const Rect& r) {
          return r.width > 0 && r.height > 0 && r.x >= 0 && r.x + r.width <= panel.width() &&
                 r.y >= divider && r.y + r.height <= footer;
        };
        for (const auto& t : home.targets_) assert(inside(t.rect));
        int actions = 0;
        for (const auto& t : home.stops_) {
          assert(inside(t.rect));
          auto hit = home.hitAt(t.rect.x + t.rect.width / 2, t.rect.y + t.rect.height / 2);
          assert(hit.kind == t.hit.kind && hit.index == t.hit.index && hit.id == t.hit.id);
          actions += hit.kind == Kind::App || hit.kind == Kind::Book || hit.kind == Kind::RowOpen;
        }
        if (!full && mode != Settings::TODAY_LOWER_POMODORO) assert(home.stopCount() > 0);
        if (full && mode == Settings::TODAY_LOWER_SCHEDULE) {
          assert(actions == 3 && home.hasGrid_ && inside(home.gridRect_));
        }
        if (full && mode == Settings::TODAY_LOWER_APPS) assert(actions == static_cast<int>(apps::recent::kMax));
        if (full && mode == Settings::TODAY_LOWER_READING) assert(actions == 4);
        if (mode == Settings::TODAY_LOWER_POMODORO) {
          assert(home.pomoRectCount_ == 1 && inside(home.pomoRects_[0]));
          assert(home.stopCount() == (phase == Phase::Idle ? 2 : 3));
          assert(home.stops_[1].rect.y >= home.pomoRects_[0].y + home.pomoRects_[0].height);
        } else break;
      }
    }
  }
  std::printf("%dx%d: focus=%d px, lower panel [%d, %d)\n", panel.width(), panel.height(), schedule.height, divider, footer);
}

}  // namespace

void lowerPanels() { exercise(nullptr); }

#ifdef TODAY_LOWER_STANDALONE
int main(int argc, char** argv) { exercise(argc == 2 ? argv[1] : nullptr); }
#endif
