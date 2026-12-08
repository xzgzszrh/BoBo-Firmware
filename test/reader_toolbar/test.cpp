#include "activities/reader/ReaderToolbarUi.h"
#include "components/UiDensity.h"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>

using Ui = ReaderToolbarUi;
using readerchrome::Hit;

static Ui::Routed tap(Ui& ui, int x, int y) {
  MappedInputManager input;
  input.snap.touchReleased = true;
  input.snap.touchX = x;
  input.snap.touchY = y;
  return ui.route(input);
}

static Ui::Routed hold(Ui& ui, int x, int y) {
  MappedInputManager input;
  input.snap.touchHeld = true;
  input.snap.touchX = x;
  input.snap.touchY = y;
  return ui.route(input);
}

// The list sheets (目录 / ⋯): white, framed, black text, their edge out of the text lines.
static void sheets(int16_t w, int16_t h, fui::Insets bezel, bool snap) {
  GfxRenderer g;
  g.device.width = w;
  g.device.height = h;
  g.device.hasTouch = true;
  g.device.safeArea = bezel;
  g.ink.assign(h, false);
  if (snap) {
    for (int y = 0; y < h; y += 40) std::fill_n(g.ink.begin() + y, std::min(28, h - y), true);
  }
  Ui toolbar(g);
  toolbar.begin();
  auto& target = toolbar.uiTarget;
  Ui::Model model;
  model.itemCount = 16;
  model.panelTitle = "Contents";
  model.rowText = [](int) { return std::string("row"); };
  model.pageClean = true;
  toolbar.setModel(model);
  toolbar.render();
  assert(target.frames.size() == 1);
  const auto sheet = target.frames.front();
  assert(sheet.bottom() == h);
  // White sheets (2.5.5): no black fill over the sheet, the text black.
  for (const auto& f : target.fills)
    assert(!(f.second == fui::Color::Black && f.first.x == 0 && f.first.width == w && f.first.y == sheet.y));
  int inked = 0;
  for (const auto& t : target.texts) {
    if (t.s == "Contents" || t.s == "row") {
      assert(t.color == fui::Color::Black);
      ++inked;
    }
  }
  assert(inked >= 2);
  // No tool row under the sheets any more: no Tool targets anywhere.
  for (int y = 0; y < h; y += 3)
    for (int x = 0; x < w; x += 7) {
      fui::Interaction hit;
      assert(!toolbar.app.hitPublished(x, y, static_cast<fui::ActionId>(Ui::Event::Tool), hit));
    }
  // The page above the sheet steps back.
  if (sheet.y > bezel.top + 4) assert(tap(toolbar, w / 2, (bezel.top + sheet.y) / 2).event == Ui::Event::Dismiss);
  // A row tap names its row.
  fui::Interaction hit;
  bool found = false;
  for (int y = std::max<int>(0, sheet.y); y < h && !found; ++y)
    found = toolbar.app.hitPublished(w / 2, y, static_cast<fui::ActionId>(Ui::Event::Row), hit);
  assert(found);
  const auto row = tap(toolbar, hit.rect.x + hit.rect.width / 2, hit.rect.y + hit.rect.height / 2);
  assert(row.event == Ui::Event::Row && row.value == hit.value);
}

// The Books chrome: the reader draws it (ReaderChromeUi) into beginChrome()'s targets; route() maps
// them onto the toolbar's events, commits on release only, and every touch frame counts as routed.
static void chrome(int16_t w, int16_t h) {
  GfxRenderer g;
  g.device.width = w;
  g.device.height = h;
  g.device.hasTouch = true;
  g.ink.assign(h, false);
  Ui toolbar(g);
  toolbar.begin();
  auto& t = toolbar.beginChrome();
  t.add(Hit::Page, 0, {0, 80, w, static_cast<int16_t>(h - 180)});
  t.add(Hit::Close, 0, {0, 0, 72, 80});
  t.add(Hit::Bookmark, 0, {static_cast<int16_t>(w - 72), 0, 72, 80});
  t.add(Hit::Contents, 0, {0, static_cast<int16_t>(h - 100), 72, 100});
  t.add(Hit::More, 0, {static_cast<int16_t>(w - 72), static_cast<int16_t>(h - 100), 72, 100});
  t.add(Hit::Track, 0, {100, static_cast<int16_t>(h - 70), static_cast<int16_t>(w - 200), 30});
  t.add(Hit::Preset, 4, {100, 200, 100, 80});  // over the page box: the later target wins
  toolbar.render();
  // The FreeInkUI screen stays empty: no FUI targets.
  fui::Interaction none;
  assert(!toolbar.app.hitPublished(w / 2, h / 2, static_cast<fui::ActionId>(Ui::Event::Dismiss), none));
  auto r = tap(toolbar, w / 2, h / 2);
  assert(r.routed && r.event == Ui::Event::Dismiss);
  r = tap(toolbar, 10, 10);
  assert(r.event == Ui::Event::Tool && r.value == Ui::ToolBack);
  r = tap(toolbar, w - 10, 10);
  assert(r.event == Ui::Event::Top && r.value == Ui::TopBookmark);
  r = tap(toolbar, 10, h - 10);
  assert(r.event == Ui::Event::Tool && r.value == Ui::ToolContents);
  r = tap(toolbar, w - 10, h - 10);  // Aa: 主题与设置 (its 更多 opens the 更多 card)
  assert(r.event == Ui::Event::Tool && r.value == Ui::ToolText);
  r = tap(toolbar, 100 + (w - 200) / 2, h - 60);
  assert(r.event == Ui::Event::Scrub && r.permille > 450 && r.permille < 550);
  r = tap(toolbar, 100, h - 60);
  assert(r.event == Ui::Event::Scrub && r.permille == 0);
  r = tap(toolbar, 150, 240);
  assert(r.event == Ui::Event::Chrome && r.value == static_cast<int>(Hit::Preset) && r.index == 4);
  // A held frame is consumed, not acted on.
  r = hold(toolbar, w / 2, h / 2);
  assert(r.routed && r.event == Ui::Event::None);
  // Back to a sheet: FUI routing again.
  Ui::Model model;
  model.itemCount = 3;
  model.panelTitle = "More";
  model.rowText = [](int) { return std::string("row"); };
  toolbar.setModel(model);
  toolbar.render();
  bool rowSeen = false;
  for (int y = 0; y < h && !rowSeen; ++y) {
    fui::Interaction hit;
    rowSeen = toolbar.app.hitPublished(w / 2, y, static_cast<fui::ActionId>(Ui::Event::Row), hit);
  }
  assert(rowSeen);
}

// The button cursor over a sheet's targets (E39P1 has no touch): across in drawing order, down /
// up to the nearest target of the next row, wrapping; targets without a row are skipped.
static void cursor() {
  readerchrome::Targets t;
  t.add(Hit::SheetClose, 0, {0, 0, 480, 300});      // the page above: not on the cursor's path
  t.add(Hit::SheetClose, 1, {16, 310, 48, 48}, 0);  // 0: ✕
  t.add(Hit::Smaller, 0, {24, 370, 104, 52}, 1);    // 1
  t.add(Hit::Larger, 0, {128, 370, 104, 52}, 1);    // 2
  t.add(Hit::Light, 0, {248, 370, 104, 52}, 1);     // 3
  t.add(Hit::Night, 0, {352, 370, 104, 52}, 1);     // 4
  for (int i = 0; i < 6; ++i) t.add(Hit::Preset, i, {24 + (i % 3) * 148, 490 + (i / 3) * 104, 136, 92}, 3 + i / 3);
  t.add(Hit::Custom, 0, {24, 700, 432, 48}, 5);  // 12 (the tiles are 6..11)
  assert(t.stepFocus(-1, 1, false) == 1 && t.stepFocus(-1, -1, false) == 12);
  assert(t.stepFocus(1, 1, false) == 2 && t.stepFocus(12, 1, false) == 1 && t.stepFocus(1, -1, false) == 12);
  // Down from ✕ to the nearest of row 1 (小), from 夜间 to the third tile (no row 2 here: no
  // front light), from a tile to the next row's.
  assert(t.stepFocus(1, 1, true) == 2);
  assert(t.stepFocus(5, 1, true) == 8);
  assert(t.stepFocus(6, 1, true) == 9 && t.stepFocus(8, 1, true) == 11);
  // Up from 自定义 (centred) to the middle tile of the second row; past the top it wraps to the bottom.
  assert(t.stepFocus(12, -1, true) == 10);
  assert(t.stepFocus(1, -1, true) == 12 && t.stepFocus(12, 1, true) == 1);
  assert(t.find(Hit::Preset, 4) == 10 && t.at(30, 100) == 0);
}

int main() {
  for (bool snap : {false, true}) {
    sheets(ui::pick(480, 684), ui::pick(800, 1216), {}, snap);
    sheets(ui::pick(480, 684), ui::pick(800, 1216), {12, 14, 24, 7}, snap);
    sheets(ui::pick(800, 1216), ui::pick(480, 684), {19, 14, 28, 4}, snap);
  }
  chrome(ui::pick(480, 684), ui::pick(800, 1216));
  cursor();
  // The chrome's button cursor: ✕, 书签, 目录, ⋯, wrapping.
  assert(Ui::stepTool(Ui::ToolBack, 1) == Ui::ToolBookmark && Ui::stepTool(Ui::ToolText, 1) == Ui::ToolBack);
  assert(Ui::stepTool(Ui::ToolBack, -1) == Ui::ToolText && Ui::stepTool(Ui::ToolContents, 1) == Ui::ToolText);
  assert(Ui::chromeFocus(Ui::ToolBack) == 0 && Ui::chromeFocus(Ui::ToolText) == 3 && Ui::chromeFocus(Ui::ToolMore) == -1);
  // The chrome's track: permille along its box.
  assert(readerchrome::Targets::permille({10, 0, 101, 5}, 60) == 500);
  printf("Reader toolbar sheets + chrome routing + cursor: %s passed\n", ui::kLargeScreen ? "Plus" : "S3");
}
