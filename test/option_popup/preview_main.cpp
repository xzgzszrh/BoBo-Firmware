// test/option_popup/preview.py: components/OptionPopup.h over a sample reader page, each scene
// also driven through handleInput. Host renders, not device screenshots.
#include <I18n.h>
#include <bobo/input.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "GfxRenderer.h"
#include "HostRenderer.h"
#include "MappedInputManager.h"
#include "activities/boboread/BoBoFlatUi.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
// Everything OptionPopup.h includes is in above, so only the popup's own members open up: the
// checks read its published hit table and cursor.
#define private public
#include "components/OptionPopup.h"
#undef private

namespace bobo::input {
namespace {
bool hostTouch = true;
}
bool boardHasTouch() { return hostTouch; }
}  // namespace bobo::input

namespace {
using Button = MappedInputManager::Button;
using Fire = std::function<void(int)>;
namespace fui = freeink::ui;

int failures = 0;

void expect(const bool ok, const char* board, const char* scene, const char* what) {
  if (ok) return;
  ++failures;
  std::fprintf(stderr, "FAIL %s %s: %s\n", board, scene, what);
}

// A reader page: wrapped body paragraphs and the status line (test/boboread_home/preview_main.cpp's
// readerPage). Filler prose, not a book.
void readerPage(const GfxRenderer& r) {
  static const char* kParagraphs[] = {
      "清晨的雾还没有散开，小镇的街道上只有零星几个行人。面包店的门已经开了，暖黄的灯光从窗户里透出来，落在湿漉漉的石板路上。",
      "她在门口停了一会儿，把围巾往上拉了拉，然后推门走了进去。店里很安静，只有烤箱偶尔发出轻微的响声。",
      "“今天想要点什么？”老板从柜台后面抬起头来问。",
      "她想了想，说要两个刚出炉的小圆面包，再加一杯热牛奶。老板点点头，转身去拿纸袋。窗外的雾慢慢变淡，远处的山渐渐露出了轮廓。",
      "这是她来到这里的第三个星期。最初的那几天，她几乎每天都会迷路，后来才慢慢记住了每一条小路的名字。",
      "回去的路上，太阳已经升得很高，街边的小摊也一个接一个地摆了出来。"};
  int top = 0, right = 0, bottom = 0, left = 0;
  r.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  const int font = UI_12_FONT_ID;
  const int margin = ui::px(20);
  const int x0 = left + margin, width = r.getScreenWidth() - left - right - 2 * margin;
  const int lineH = r.getLineHeight(font) * 3 / 2;
  const int indent = 2 * r.getTextWidth(font, "字");
  const int foot = r.getScreenHeight() - bottom - ui::px(28);
  int y = top + ui::px(16);
  for (const char* p : kParagraphs) {
    const char* s = p;
    bool first = true;
    while (*s && y + lineH <= foot) {
      const int avail = width - (first ? indent : 0);
      std::string line;
      const char* q = s;
      while (*q) {
        int n = 1;
        const auto c = static_cast<unsigned char>(*q);
        if (c >= 0xF0) n = 4;
        else if (c >= 0xE0) n = 3;
        else if (c >= 0xC0) n = 2;
        const std::string next = line + std::string(q, n);
        if (!line.empty() && r.getTextWidth(font, next.c_str()) > avail) break;
        line = next;
        q += n;
      }
      r.drawText(font, x0 + (first ? indent : 0), y, line.c_str());
      y += lineH;
      s = q;
      first = false;
    }
    y += lineH / 3;
  }
  r.drawText(SMALL_FONT_ID, x0, foot + ui::px(6), "第三章 雾");
  const char* page = "19 / 42";
  r.drawText(SMALL_FONT_ID, x0 + width - r.getTextWidth(SMALL_FONT_ID, page), foot + ui::px(6), page);
}

const char* const kSpacing[] = {"紧凑", "标准", "适中", "宽松", "很宽"};
const char* const kDelete[] = {"取消", "删除"};
const char* const kSaver[] = {"临时允许联网", "保持超省电", "不再提醒"};
const char* const kOk[] = {"好"};
const char* const kSizes[] = {"12", "13", "14", "15", "16", "17", "18", "19",
                              "20", "21", "22", "23", "24", "25", "26", "28"};

struct Scene {
  const char* name;
  bool touch;   // the board has a touch panel (no list cursor until it moves)
  int navNext;  // NavNext presses before the picture
  int options;
  void (*show)(OptionPopup&, Fire);
};

const Scene kScenes[] = {
    {"list5", true, 0, 5, [](OptionPopup& p, Fire f) { p.show("行间距", kSpacing, 5, 1, std::move(f)); }},
    {"list5-keys", false, 1, 5, [](OptionPopup& p, Fire f) { p.show("行间距", kSpacing, 5, 1, std::move(f)); }},
    {"message2", true, 0, 2,
     [](OptionPopup& p, Fire f) {
       p.showMessage("删除 2 个书签？", "第三章和第五章里的这两处书签会被删除，删除后不能恢复。", kDelete, 2, 1,
                     std::move(f));
     }},
    {"message3", true, 0, 3,
     [](OptionPopup& p, Fire f) {
       p.showMessage("您已开启超省电模式",
                     "超省电模式下 Wi-Fi 和后台联网都关闭，商店、同步、更新、AI 等需要联网的功能暂时用不了。", kSaver,
                     3, 0, std::move(f));
     }},
    {"message1", true, 0, 1, [](OptionPopup& p, Fire f) { p.showMessage("书签", "暂无书签", kOk, 1, 0, std::move(f)); }},
    {"headline2", true, 0, 2,
     [](OptionPopup& p, Fire f) { p.show("从最近阅读中移除？", "三体：地球往事", kDelete, 2, 0, std::move(f)); }},
    {"list16", false, 0, 16, [](OptionPopup& p, Fire f) { p.show("字号", kSizes, 16, 7, std::move(f)); }},
};

fui::Point centre(const fui::Rect& r) {
  return fui::Point{static_cast<int16_t>(r.x + r.width / 2), static_cast<int16_t>(r.y + r.height / 2)};
}

bool inside(const fui::Rect& outer, const fui::Rect& r) {
  return r.x >= outer.x && r.y >= outer.y && r.right() <= outer.right() && r.bottom() <= outer.bottom();
}

// A fresh popup of the scene, rendered once (the first render opens the touch gate), then one input.
struct Probe {
  OptionPopup popup;
  MappedInputManager input;
  int fired = -2;
  explicit Probe(const Scene& s) {
    s.show(popup, [this](const int i) { fired = i; });
    HostPanel panel;
    popup.render(panel.renderer);
  }
  void handle() { popup.handleInput(input, [] {}); }
};

void scene(const char* dir, const char* board, const Scene& s) {
  bobo::input::hostTouch = s.touch;
  Probe shown(s);
  for (int i = 0; i < s.navNext; ++i) {
    shown.input.queuePress(Button::NavNext);
    shown.handle();
  }
  HostPanel panel;
  const GfxRenderer& r = panel.renderer;
  readerPage(r);
  shown.popup.render(r);
  panel.writePng(std::string(dir) + "/" + board + "-popup-" + s.name + ".png");

  const fui::Interaction* hits = shown.popup.interactions.publishedData();
  const int n = static_cast<int>(shown.popup.interactions.publishedCount());
  expect(n == s.options + 1, board, s.name, "one hit rect for the card and one per option");
  if (n != s.options + 1) return;
  const fui::Rect card = hits[0].rect;
  std::printf("%s %-10s card %3d,%3d %3dx%3d  options:", board, s.name, card.x, card.y, card.width, card.height);
  for (int i = 1; i < n; ++i) {
    const fui::Rect& o = hits[i].rect;
    std::printf(" %d,%d %dx%d", o.x, o.y, o.width, o.height);
  }
  std::printf("\n");

  const int W = r.getScreenWidth(), H = r.getScreenHeight();
  expect(hits[0].action == OptionPopup::ACTION_CHROME, board, s.name, "the card is the chrome guard");
  expect(std::abs(card.x * 2 + card.width - W) <= 1, board, s.name, "card centred across");
  expect(card.width <= W - 2 * ui::px(46), board, s.name, "card inset from the screen sides");
  expect(card.y >= 0 && card.bottom() <= H, board, s.name, "card on screen");
  const int midY = card.y + card.height / 2, midX = card.x + card.width / 2;
  expect(panel.ink(card.x, midY) && panel.ink(card.right() - 1, midY) && panel.ink(midX, card.y) &&
             panel.ink(midX, card.bottom() - 1),
         board, s.name, "2 px outline on all four sides");
  for (int i = 1; i < n; ++i) {
    expect(hits[i].action == OptionPopup::ACTION_OPTION && hits[i].value == i - 1, board, s.name, "option order");
    expect(inside(card, hits[i].rect), board, s.name, "option inside the card");
    if (s.options <= 5) expect(hits[i].rect.height >= ui::chrome::kTouch, board, s.name, "option touch-sized");
    for (int j = 1; j < i; ++j) {
      const fui::Rect& a = hits[i].rect;
      const fui::Rect& b = hits[j].rect;
      const bool apart = a.x >= b.right() || b.x >= a.right() || a.y >= b.bottom() || b.y >= a.bottom();
      expect(apart, board, s.name, "options do not overlap");
    }
  }

  // A tap on each option's centre fires it and closes the popup.
  for (int i = 0; i < s.options; ++i) {
    Probe p(s);
    const fui::Point c = centre(hits[i + 1].rect);
    p.input.queueTap(c.x, c.y);
    p.handle();
    expect(p.fired == i && !p.popup.isActive(), board, s.name, "tap on an option fires it");
  }
  // A tap on the title keeps it open; one outside the card closes it without firing.
  {
    Probe p(s);
    const int y = card.y + ui::px(36);
    expect(y < hits[1].rect.y, board, s.name, "title above the options");
    p.input.queueTap(midX, y);
    p.handle();
    expect(p.fired == -2 && p.popup.isActive(), board, s.name, "tap on the title keeps the popup");
  }
  {
    Probe p(s);
    p.input.queueTap(card.x / 2, std::max(0, card.y - ui::px(20)));
    p.handle();
    expect(p.fired == -2 && !p.popup.isActive(), board, s.name, "tap outside closes without firing");
  }
  // A touch-down on another option moves the cursor there: its row / capsule turns black.
  {
    Probe p(s);
    const int k = (p.popup.selectedIndex + 1) % s.options;
    const fui::Rect target = hits[k + 1].rect;
    const fui::Point c = centre(target);
    p.input.queueTouchDown(c.x, c.y);
    p.handle();
    expect(p.popup.selectedIndex == k && p.popup.isActive(), board, s.name, "touch-down moves the cursor");
    HostPanel moved;
    p.popup.render(moved.renderer);
    if (s.options > 1) {
      const int probeY = target.y + ui::px(4) + 3;
      expect(moved.ink(c.x, probeY), board, s.name, "the cursor's row / capsule is black");
      const fui::Rect other = hits[(k + 1) % s.options + 1].rect;
      expect(!moved.ink(other.x + other.width / 2, other.y + ui::px(4) + 3), board, s.name,
             "the other rows / capsules are white");
    }
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  for (const Scene& s : kScenes) scene(argv[1], argv[2], s);
  if (failures) std::fprintf(stderr, "%s: %d check(s) failed\n", argv[2], failures);
  return failures ? 1 : 0;
}
