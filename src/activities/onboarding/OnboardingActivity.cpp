#include "OnboardingActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/input.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <string>
#include <utility>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "Onboarding.h"
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/settings/SystemFontActivity.h"
#include "ai/AiProviderSettings.h"
#include "ai/VoiceAssistant.h"
#include "components/AppIconUi.h"
#include "components/AvatarUi.h"
#include "components/BoBoBrand.h"
#include "components/BraunKeys.h"
#include "components/ButtonDevice.h"
#include "components/HeaderBackTapTarget.h"
#include "components/LanguagePickerUi.h"
#include "components/PlannerUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "fonts/FontGuide.h"
#include "fonts/SystemFont.h"
#include "network/BoBoCloud.h"

namespace chrome = ui::chrome;
using Step = OnboardingActivity::Step;

namespace {

// Every page is the mockup's 480 x 800 page
// at ui::px scale, centred: on the 480 x 800 screens a design coordinate is
// the pixel itself, on the Plus the page is 1.25x with a margin around it.
struct Page {
  int ox = 0;
  int oy = 0;
  int x(const int v) const { return ox + ui::px(v); }
  int y(const int v) const { return oy + ui::px(v); }
  Rect box(const int bx, const int by, const int w, const int h) const {
    return Rect{x(bx), y(by), ui::px(w), ui::px(h)};
  }
};

Page pageOf(const GfxRenderer& r) {
  Page p;
  p.ox = (r.getScreenWidth() - ui::px(480)) / 2;
  const int availH = buttonui::kEnabled ? (r.getScreenHeight() - buttonui::kGuideBarHeight) : r.getScreenHeight();
  p.oy = (availH - ui::px(800)) / 2;
  return p;
}

bool hit(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

// Page dots: welcome .. done (the language page has none).
constexpr int kDots = 8;
// The AI page, top to bottom: BoBo AI, 小智, 暂不开启.
constexpr voice::Route kRoutes[] = {voice::Route::Cloud, voice::Route::Xiaozhi, voice::Route::Off};
constexpr int kRouteCount = sizeof(kRoutes) / sizeof(kRoutes[0]);
constexpr int kXiaozhiRoute = 1;
static_assert(kRoutes[kXiaozhiRoute] == voice::Route::Xiaozhi, "the note sits under the 小智 card");
// With 小智 picked, one static line under its card says BoBo's memory
// and reading habits stay out (the line AI settings show as a toast on switching); the
// cards after it move down by this much (design px).
constexpr int kRouteNoteH = 28;

// Tap targets, shared by render() and loop().
// The language card's rows (components/LanguagePickerUi: 84 high each).
constexpr int kLanguageTop = 300;
Rect languageRect(const Page& p, const int i) { return p.box(24, kLanguageTop + i * 84, 432, 84); }
Rect connectRect(const Page& p, const int i) { return p.box(24, 120 + i * 104, 432, 88); }
// `selected`: the card drawn as picked (the 小智 note pushes the cards after it down).
Rect routeRect(const Page& p, const int i, const int selected) {
  const int shift = selected == kXiaozhiRoute && i > kXiaozhiRoute ? kRouteNoteH : 0;
  return p.box(24, 112 + i * 100 + shift, 432, 84);
}
Rect buttonRect(const Page& p) { return p.box(136, 636, 208, 52); }
// 跳过 sits in the screen's top-right corner; its target is larger than the word.
Rect skipRect(const GfxRenderer& r) { return Rect{r.getScreenWidth() - ui::px(120), 0, ui::px(120), ui::px(64)}; }

int languageIndex() { return std::max(0, langui::indexOf(I18N.getLanguage())); }

int routeIndex() {
  for (int i = 0; i < kRouteCount; ++i)
    if (static_cast<uint8_t>(kRoutes[i]) == SETTINGS.aiVoiceRoute) return i;
  return kRouteCount - 1;
}

// A network is saved (it joins on its own), or the radio is on one now.
bool wifiDone() { return bobo::net::wifi::connected() || WIFI_STORE.getCredentialCount() > 0; }

// A 2 px line at any angle: the 1 px line and copies one pixel right and down.
void line2(const GfxRenderer& r, const int x1, const int y1, const int x2, const int y2) {
  r.drawLine(x1, y1, x2, y2, true);
  r.drawLine(x1 + 1, y1, x2 + 1, y2, true);
  r.drawLine(x1, y1 + 1, x2, y2 + 1, true);
}

void centeredText(const GfxRenderer& r, const int fontId, const int cx, const int y, const char* text,
                  const bool black = true) {
  r.drawText(fontId, cx - r.getTextWidth(fontId, text) / 2, y, text, black);
}

// The frame of every page after the language one: 跳过 (or 稍后) at the top
// right, the title, the copy (its "\n" is the designed line break; each part
// wraps on its own, four lines at most), the black button and the page dots.
void drawFrame(const GfxRenderer& r, const Page& p, const int dot, const char* title, const char* body,
               const char* button, const char* skip) {
  if (skip) {
    r.drawText(SMALL_FONT_ID, r.getScreenWidth() - ui::px(24) - r.getTextWidth(SMALL_FONT_ID, skip), ui::px(26), skip);
  }
  const int width = ui::px(432);
  r.drawCenteredText(UI_12_FONT_ID, p.y(444), r.truncatedText(UI_12_FONT_ID, title, width).c_str());
  const std::string copy = body;
  int line = 0;
  size_t from = 0;
  while (line < 4) {
    const size_t to = copy.find('\n', from);
    const std::string part = copy.substr(from, to == std::string::npos ? std::string::npos : to - from);
    for (const auto& text : plannerui::wrapLines(r, UI_10_FONT_ID, part, width, std::min(2, 4 - line))) {
      r.drawCenteredText(UI_10_FONT_ID, p.y(496 + 32 * line), text.c_str());
      ++line;
    }
    if (to == std::string::npos) break;
    from = to + 1;
  }
  chrome::pill(r, buttonRect(p), UI_10_FONT_ID, button, true);
  chrome::pageDots(r, p.box(0, 720, 480, 16), kDots, dot);
}

// The guide's first page: the logo, 选择语言 in the language in use with the
// prompt in all three under it, the language card (a tap switches the page at
// once: the rest of the guide follows), where to change it later, and 下一步.
void drawLanguage(GfxRenderer& r, const Page& p, const int selected) {
  const int logo = ui::px(88);
  BoBoBrand::drawLogo(r, (r.getScreenWidth() - logo) / 2, p.y(92), logo);
  r.drawCenteredText(UI_12_FONT_ID, p.y(214), tr(STR_GUIDE_LANGUAGE_TITLE));
  r.drawCenteredText(SMALL_FONT_ID, p.y(252), tr(STR_GUIDE_LANGUAGE_PROMPT));
  langui::draw(r, p.box(24, kLanguageTop, 432, 84 * langui::kCount), selected);
  r.drawCenteredText(SMALL_FONT_ID, p.y(kLanguageTop + 84 * langui::kCount + 20), tr(STR_GUIDE_LANGUAGE_HINT));
  chrome::pill(r, buttonRect(p), UI_10_FONT_ID, tr(STR_GUIDE_NEXT), true);
}

void drawWelcome(GfxRenderer& r, const Page& p) {
  const int height = ui::px(76);
  BoBoBrand::drawLockup(r, (r.getScreenWidth() - BoBoBrand::lockupWidth(height)) / 2,
                        p.y(buttonui::kEnabled ? 170 : 100), height);
  if constexpr (buttonui::kEnabled) {
    chrome::grille(r, p.box(180, 320, 120, 20));
  } else {
    // The same two independent regions as Today, in screen order.
    const Rect home = p.box(80, 212, 320, 144);
    chrome::card(r, home);
    chrome::rule(r, p.x(96), p.y(284), ui::px(288));
    centeredText(r, UI_10_FONT_ID, p.x(240), chrome::textTop(r, UI_10_FONT_ID, home.y, ui::px(72)),
                 tr(STR_TODAY_FOCUS_PICKER));
    centeredText(r, UI_10_FONT_ID, p.x(240), chrome::textTop(r, UI_10_FONT_ID, p.y(284), ui::px(72)),
                 tr(STR_HOME3_LOWER_PICKER));
  }
}

// The device from the front (the mockup's device()) with its AI key on the
// right edge, upper part, and a bracket that splits the key into its two
// gestures: a press talks with the AI, a hold records a capsule.
void drawKey(const GfxRenderer& r, const Page& p) {
  constexpr int x = 76, y = 108, w = 156, h = 272;
  r.drawRoundedRect(p.x(x), p.y(y), ui::px(w), ui::px(h), chrome::kStroke, ui::px(18), true);
  r.drawRoundedRect(p.x(x + 12), p.y(y + 14), ui::px(w - 24), ui::px(h - 62), chrome::kHairline, ui::px(4), true);
  chrome::fillCircle(r, p.x(x + 21), p.y(y + h - 33), ui::px(18));
  chrome::strokeCapsule(r, p.box(x + w - 76, y + h - 34, 30, 18));
  chrome::strokeCapsule(r, p.box(x + w - 40, y + h - 34, 30, 18));
  constexpr int ky = y + 64;
  r.fillRoundedRect(p.x(x + w - 1), p.y(ky), ui::px(8), ui::px(44), ui::px(3), Color::Black);
  constexpr int bx = x + w + 26;
  r.fillRect(p.x(x + w + 9), p.y(ky + 22), ui::px(17), ui::px(2));
  r.fillRect(p.x(bx), p.y(ky - 20), ui::px(2), ui::px(124));
  r.fillRect(p.x(bx), p.y(ky - 20), ui::px(14), ui::px(2));
  r.fillRect(p.x(bx), p.y(ky + 102), ui::px(14), ui::px(2));
  const int tx = p.x(bx + 22);
  const int textW = p.x(456) - tx;
  if (!bobo::input::caps().aiKey) {
    // SiFli gyd7n6 (no AI key): the upper key held 0.5 s is the AI key's hold (a capsule); AI chat is in the quick
    // menu (a side pulled to the bottom, or Up + Down together).
    plannerui::line(r, UI_12_FONT_ID, tx, p.y(ky - 38), textW, tr(STR_GUIDE_KEY_UP_HOLD_NO_KEY));
    plannerui::line(r, SMALL_FONT_ID, tx, p.y(ky - 6), textW, tr(STR_GUIDE_KEY_HOLD_HINT));
    plannerui::line(r, UI_12_FONT_ID, tx, p.y(ky + 84), textW, tr(STR_GUIDE_KEY_MENU_NO_KEY));
    plannerui::line(r, SMALL_FONT_ID, tx, p.y(ky + 116), textW, tr(STR_GUIDE_KEY_TAP_HINT));
    return;
  }
  plannerui::line(r, UI_12_FONT_ID, tx, p.y(ky - 38), textW, tr(STR_GUIDE_KEY_TAP));
  plannerui::line(r, SMALL_FONT_ID, tx, p.y(ky - 6), textW, tr(STR_GUIDE_KEY_TAP_HINT));
  plannerui::line(r, UI_12_FONT_ID, tx, p.y(ky + 84), textW, tr(STR_GUIDE_KEY_HOLD));
  plannerui::line(r, SMALL_FONT_ID, tx, p.y(ky + 116), textW, tr(STR_GUIDE_KEY_HOLD_HINT));
}

// A capsule with a voice wave, sorted into what BoBo keeps: to-dos, the
// journal and memory, in the shape grammar (○ □ ◇).
void drawCapsule(const GfxRenderer& r, const Page& p) {
  constexpr int cx = 240, cy = 150;
  chrome::strokeCapsule(r, p.box(cx - 70, cy - 30, 140, 60));
  constexpr int bars[][2] = {{-30, 10}, {-18, 22}, {-6, 14}, {6, 26}, {18, 12}, {30, 18}};
  for (const auto& bar : bars) {
    const int bh = ui::px(bar[1]);
    r.fillRoundedRect(p.x(cx + bar[0] - 2), p.y(cy) - bh / 2, ui::px(4), bh, ui::px(2), Color::Black);
  }
  constexpr int ys = 300;
  constexpr planner::Glyph kinds[] = {planner::Glyph::Human, planner::Glyph::Ai, planner::Glyph::Mixed};
  const char* names[] = {tr(STR_GUIDE_TODO), tr(STR_APP_JOURNAL), tr(STR_APP_MEMORY)};
  for (int i = 0; i < 3; ++i) {
    const int x = cx + (i - 1) * 124;
    line2(r, p.x(cx + (i - 1) * 30), p.y(cy + 34), p.x(x), p.y(ys - 34));
    plannerui::glyph(r, kinds[i], planner::GlyphState::Todo, p.x(x), p.y(ys), ui::px(32));
    centeredText(r, UI_10_FONT_ID, p.x(x), p.y(ys + 26), names[i]);
  }
}

// Mine is a tab inside the store, not the list of all installed apps.
void drawApps(const GfxRenderer& r, const Page& p) {
  chrome::card(r, p.box(48, 120, 384, 228));
  centeredText(r, UI_12_FONT_ID, p.x(240), chrome::textTop(r, UI_12_FONT_ID, p.y(120), ui::px(76)), tr(STR_APP_STORE));
  const char* tabs[] = {tr(STR_STORE3_TAB_FEATURED), tr(STR_STORE3_TAB_MINE)};
  const char* labels[] = {tr(STR_STORE_GET), tr(STR_MINE_SECTION)};
  for (int i = 0; i < 2; ++i) {
    const int y = 196 + 76 * i;
    chrome::rule(r, p.x(64), p.y(y), ui::px(352));
    plannerui::line(r, UI_10_FONT_ID, p.x(80), chrome::textTop(r, UI_10_FONT_ID, p.y(y), ui::px(76)), ui::px(158),
                    tabs[i]);
    chrome::pill(r, p.box(240, y + 16, 160, 44), SMALL_FONT_ID, labels[i], false);
  }
}

// Wi-Fi and the BoBo account, a card each: its state and the button that
// opens its page, or a tick once it is set up.
void drawConnect(const GfxRenderer& r, const Page& p, const int focusIndex) {
  const bool wifiOn = bobo::net::wifi::connected();
  const std::string ssid = wifiOn ? std::string(bobo::net::wifi::ssid().c_str()) : WIFI_STORE.getLastConnectedSsid();
  const auto account = bobocloud::status();
  for (int i = 0; i < 2; ++i) {
    const Rect row = connectRect(p, i);
    chrome::card(r, row);
    const int d = ui::px(52);
    const int cx = row.x + ui::px(44);
    const int cy = row.y + row.height / 2;
    if constexpr (buttonui::kEnabled) {
      if (focusIndex == i) {
        r.drawRoundedRect(row.x, row.y, row.width, row.height, ui::pick(3, 4), chrome::kCardRadius, true);
      }
    } else {
      (void)focusIndex;
    }
    bool done = false;
    std::string state;
    const char* action = nullptr;
    if (i == 0) {
      ui::keys::Face face;
      face.glyph = ui::keys::Glyph::Wifi;
      ui::keys::roundKey(r, cx, cy, d, face, false);
      done = wifiDone();
      if (!done)
        state = tr(STR_GUIDE_WIFI_OFF);
      else
        state = ssid.empty() ? std::string(tr(STR_GUIDE_WIFI_ON)) : ssid;
      action = tr(STR_CONNECT);
    } else {
      avatar::draw(r, cx - d / 2, cy - d / 2, d);
      done = account.bound;
      if (!done)
        state = tr(STR_GUIDE_ACCOUNT_OFF);
      else
        state = account.ownerName.empty() ? std::string(tr(STR_GUIDE_ACCOUNT_ON)) : account.ownerName;
      action = tr(STR_BOBO_SIGN_IN);
    }
    int right = row.x + row.width - ui::px(16);
    if (done) {
      const int tick = ui::px(28);
      plannerui::checkCircle(r, right - tick, cy - tick / 2, tick, true);
      right -= tick;
    } else {
      const int pw = chrome::pillWidth(r, SMALL_FONT_ID, action);
      chrome::pill(r, Rect{right - pw, cy - ui::px(18), pw, ui::px(36)}, SMALL_FONT_ID, action, false);
      right -= pw;
    }
    const int tx = row.x + ui::px(88);
    const int textW = right - ui::px(12) - tx;
    plannerui::line(r, UI_12_FONT_ID, tx, row.y + ui::px(18), textW,
                    i == 0 ? tr(STR_GUIDE_WIFI) : tr(STR_BOBO_ACCOUNT));
    plannerui::line(r, SMALL_FONT_ID, tx, row.y + ui::px(50), textW, state);
  }
}

// The system font's two editions, a card each: 标准版 (ticked and locked: required)
// and 完整版 (a tap ticks it: optional), with what each covers and the size it
// downloads, or 已安装. Under them, where the other fonts are.
void drawFonts(const GfxRenderer& r, const Page& p, const OnboardingActivity::FontsInfo& fonts, const bool wantFull,
               const int focusIndex) {
  for (int i = 0; i < 2; ++i) {
    const Rect row = connectRect(p, i);
    chrome::card(r, row);
    const int d = ui::px(52);
    const int cx = row.x + ui::px(44);
    const int cy = row.y + row.height / 2;
    if constexpr (buttonui::kEnabled) {
      if (i == 1 && focusIndex == 1 && !fonts.full) {
        r.drawRoundedRect(row.x, row.y, row.width, row.height, ui::pick(3, 4), chrome::kCardRadius, true);
      }
    } else {
      (void)focusIndex;
    }
    // A type specimen in a rounded key: 宋 for 标准版, 字 for 完整版.
    r.drawRoundedRect(cx - d / 2, cy - d / 2, d, d, chrome::kStroke, ui::px(12), true);
    const char* glyph = i == 0 ? tr(STR_GUIDE_FONTS_GLYPH_SYSTEM) : tr(STR_GUIDE_FONTS_GLYPH_MORE);
    centeredText(r, UI_12_FONT_ID, cx, chrome::textTop(r, UI_12_FONT_ID, cy - d / 2, d), glyph);
    const bool installed = i == 0 ? fonts.standard : fonts.full;
    const bool ticked = i == 0 || installed || wantFull;
    std::string state;
    if (installed) {
      state = tr(STR_FONT3_INSTALLED);
    } else {
      char line[96];
      snprintf(line, sizeof(line), i == 0 ? tr(STR_SYSFONT_STD_DESC) : tr(STR_SYSFONT_FULL_DESC),
               sysfont::sizeText(i == 0 ? fonts.standardSize : fonts.fullSize).c_str());
      state = line;
    }
    const int tick = ui::px(28);
    const int right = row.x + row.width - ui::px(16) - tick;
    plannerui::checkCircle(r, right, cy - tick / 2, tick, ticked);
    const int tx = row.x + ui::px(88);
    const int textW = right - ui::px(12) - tx;
    plannerui::line(r, UI_12_FONT_ID, tx, row.y + ui::px(18), textW,
                    i == 0 ? tr(STR_SYSFONT_STD_NAME) : tr(STR_SYSFONT_FULL_NAME));
    plannerui::line(r, SMALL_FONT_ID, tx, row.y + ui::px(50), textW, state);
  }
  // Other fonts: 设置 > 阅读 > 管理字体, any time.
  const int hintW = ui::px(432);
  int y = p.y(332);
  for (const auto& text : plannerui::wrapLines(r, SMALL_FONT_ID, tr(STR_SYSFONT_EDITIONS_HINT), hintW, 2)) {
    r.drawCenteredText(SMALL_FONT_ID, y, text.c_str());
    y += r.getLineHeight(SMALL_FONT_ID);
  }
  // Faster from a PC: the website's flash page imports the font over USB (the page moves on by itself).
  if (!fonts.satisfied) {
    y += ui::px(8);
    for (const auto& text : plannerui::wrapLines(r, SMALL_FONT_ID, tr(STR_GUIDE_FONTS_USB_HINT), hintW, 2)) {
      r.drawCenteredText(SMALL_FONT_ID, y, text.c_str());
      y += r.getLineHeight(SMALL_FONT_ID);
    }
  }
}

// The chat services, a card each with a radio; the one in use is marked.
void drawAssistant(const GfxRenderer& r, const Page& p, const int selected) {
  const char* titles[] = {tr(STR_GUIDE_AI_BOBO), tr(STR_AI_ROUTE_XIAOZHI), tr(STR_GUIDE_AI_OFF)};
  const char* hints[] = {tr(STR_GUIDE_AI_BOBO_HINT), tr(STR_GUIDE_AI_XIAOZHI_HINT), tr(STR_GUIDE_AI_OFF_HINT)};
  for (int i = 0; i < kRouteCount; ++i) {
    const Rect card = routeRect(p, i, selected);
    chrome::card(r, card);
    if (i == selected)
      r.drawRoundedRect(card.x, card.y, card.width, card.height, ui::pick(3, 4), chrome::kCardRadius, true);
    const int d = ui::px(22);
    plannerui::checkCircle(r, card.x + ui::px(34) - d / 2, card.y + (card.height - d) / 2, d, i == selected);
    const int tx = card.x + ui::px(64);
    const int textW = card.x + card.width - ui::px(16) - tx;
    plannerui::line(r, UI_12_FONT_ID, tx, card.y + ui::px(16), textW, titles[i]);
    plannerui::line(r, SMALL_FONT_ID, tx, card.y + ui::px(48), textW, hints[i]);
    if (i == kXiaozhiRoute && i == selected)
      plannerui::line(r, SMALL_FONT_ID, tx, card.y + card.height + ui::px(4), textW, tr(STR_AI_XZ_SWITCHED));
  }
}

// What to remember: the AI key's two gestures, the status bar, Back.
void drawTips(const GfxRenderer& r, const Page& p) {
  const char* what[] = {
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_FRONT) : tr(STR_GUIDE_TIP_TAP),
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_SIDE) : tr(STR_GUIDE_TIP_HOLD),
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_PWR_TAP) : tr(STR_GUIDE_TIP_BAR),
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_PWR_HOLD) : tr(STR_GUIDE_TIP_SWIPE),
  };
  const char* does[] = {
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_FRONT_DO) : tr(STR_GUIDE_TIP_TAP_DO),
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_SIDE_DO) : tr(STR_GUIDE_KEY_HOLD_HINT),
#if defined(BOBO_LITE) && BOBO_LITE
      // BoBoLite: the power key's click records a 闪念胶囊 (ActivityManager::openPetFromPowerKey).
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_PWR_TAP_DO_LITE) : tr(STR_GUIDE_TIP_BAR_DO),
#else
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_PWR_TAP_DO) : tr(STR_GUIDE_TIP_BAR_DO),
#endif
      buttonui::kEnabled ? tr(STR_GUIDE_BTN_TIP_PWR_HOLD_DO) : tr(STR_GUIDE_TIP_SWIPE_DO),
  };
  if (!buttonui::kEnabled && !bobo::input::caps().aiKey) {
    // No AI key (SiFli): the upper key's hold records a capsule; the quick menu (side pull / Up + Down) has the rest.
    what[0] = tr(STR_GUIDE_KEY_UP_HOLD_NO_KEY);
    does[0] = tr(STR_GUIDE_KEY_HOLD_HINT);
    what[1] = tr(STR_GUIDE_TIP_MENU_NO_KEY);
    does[1] = tr(STR_GUIDE_TIP_MENU_DO_NO_KEY);
  }
  constexpr int kRows = 4;
  const Rect card = p.box(24, 116, 432, 60 * kRows);
  chrome::card(r, card);
  const int rowH = ui::px(60);
  const int pad = ui::px(20);
  for (int i = 0; i < kRows; ++i) {
    const int y = card.y + i * rowH;
    if (i) chrome::rule(r, card.x + ui::px(16), y, card.width - ui::px(32));
    const int doesW = r.getTextWidth(SMALL_FONT_ID, does[i]);
    r.drawText(SMALL_FONT_ID, card.x + card.width - pad - doesW, chrome::textTop(r, SMALL_FONT_ID, y, rowH), does[i]);
    plannerui::line(r, UI_10_FONT_ID, card.x + pad, chrome::textTop(r, UI_10_FONT_ID, y, rowH),
                    card.width - pad * 2 - doesW - ui::px(12), what[i]);
  }
}

}  // namespace

OnboardingActivity::OnboardingActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Step first,
                                       const bool replay)
    : Activity("Onboarding", renderer, mappedInput), step_(first), first_(first), replay_(replay) {}

void OnboardingActivity::onEnter() {
  Activity::onEnter();
  fontInstalls_ = sysfont::installCount();
  requestUpdate();
}

void OnboardingActivity::onExit() {
  if (!replay_ && !activityManager.sleeping()) onboarding::markDone();
  Activity::onExit();
}

void OnboardingActivity::loop() {
  using Button = MappedInputManager::Button;
  // The font installed meanwhile from elsewhere (the website over USB, debug/FontUsb): the font
  // page shows it, and moves on once nothing ticked is missing.
  if (step_ == Step::Fonts && sysfont::installCount() != fontInstalls_) {
    refreshFonts();
    if (!fontsPending()) {
      if (bobo::net::wifi::connected()) fontguide::markShown();
      go(Step::Assistant);
    } else {
      requestUpdate();
    }
    return;
  }
  // Back = the key or the left-edge swipe.
  if (mappedInput.wasReleased(Button::Back)) {
    back();
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    handleTap(x, y);
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm)) {
    advance();
    return;
  }
  if (mappedInput.wasPressed(Button::NavPrevious))
    move(-1);
  else if (mappedInput.wasPressed(Button::NavNext))
    move(1);
}

void OnboardingActivity::handleTap(const int x, const int y) {
  const Page p = pageOf(renderer);
  switch (step_) {
    case Step::Language:
      // A language switches the page at once (the rest of the guide follows); 下一步 moves on.
      for (int i = 0; i < langui::kCount; ++i) {
        if (!hit(languageRect(p, i), x, y)) continue;
        setLanguage(i);
        return;
      }
      if (hit(buttonRect(p), x, y)) advance();
      return;
    case Step::Connect:
      if (hit(connectRect(p, 0), x, y) && !wifiDone()) {
        openWifi();
        return;
      }
      if (hit(connectRect(p, 1), x, y) && !bobocloud::status().bound) {
        openAccount();
        return;
      }
      break;
    case Step::Fonts:
      // 标准版 cannot be unticked: a tap on it downloads it while it is missing.
      if (hit(connectRect(p, 0), x, y)) {
        if (!fonts_.satisfied) openSystemFont();
        return;
      }
      // 完整版: a tap ticks or unticks it (not once it is installed).
      if (hit(connectRect(p, 1), x, y)) {
        if (!fonts_.full) {
          {
            RenderLock lock(*this);
            wantFull_ = !wantFull_;
          }
          requestUpdate();
        }
        return;
      }
      break;
    case Step::Assistant:
      for (int i = 0; i < kRouteCount; ++i) {
        if (!hit(routeRect(p, i, pendingRouteIndex_ < 0 ? routeIndex() : pendingRouteIndex_), x, y)) continue;
        setRoute(static_cast<uint8_t>(kRoutes[i]));
        return;
      }
      break;
    default:
      break;
  }
  // The font step has no 跳过 (the font is required).
  if (step_ != Step::Done && step_ != Step::Fonts && hit(skipRect(renderer), x, y)) {
    // 稍后 on the connect page only moves on; 跳过 ends the guide.
    if (step_ == Step::Connect)
      go(Step::Fonts);
    else
      end();
    return;
  }
  if (hit(buttonRect(p), x, y)) advance();
}

void OnboardingActivity::go(const Step next) {
  // The font page draws the editions' state: check it here, not on the render task.
  if (next == Step::Fonts) refreshFonts();
  {
    RenderLock lock(*this);
    pendingRouteIndex_ = -1;
    focusIndex_ = 0;
    if constexpr (buttonui::kEnabled) {
      if (next == Step::Connect) {
        if (!wifiDone())
          focusIndex_ = 0;
        else if (!bobocloud::status().bound)
          focusIndex_ = 1;
        else
          focusIndex_ = 2;
      }
    }
    step_ = next;
  }
  requestUpdate();
}

void OnboardingActivity::back() {
  if (step_ != first_) {
    if constexpr (buttonui::kEnabled) {
      if (step_ == Step::Connect && first_ <= Step::Welcome) {
        go(Step::Welcome);
        return;
      }
    }
    go(static_cast<Step>(static_cast<uint8_t>(step_) - 1));
    return;
  }
  // The first-boot guide has nothing before its language page.
  if (replay_) finish();
}

void OnboardingActivity::advance() {
  if (step_ == Step::Done) {
    end();
    return;
  }
  if constexpr (buttonui::kEnabled) {
    if (step_ == Step::Welcome) {
      go(Step::Connect);
      return;
    }
    if (step_ == Step::Connect) {
      if (focusIndex_ == 0 && !wifiDone()) {
        openWifi();
        return;
      }
      if (focusIndex_ == 1 && !bobocloud::status().bound) {
        openAccount();
        return;
      }
      go(Step::Fonts);
      return;
    }
    if (step_ == Step::Fonts && focusIndex_ == 1 && !fonts_.full) {
      {
        RenderLock lock(*this);
        wantFull_ = !wantFull_;
      }
      requestUpdate();
      return;
    }
  }
  if (step_ == Step::Fonts) {
    if (fontsPending()) {
      openSystemFont();
      return;
    }
    // The page pointed to 管理字体 (other fonts): no separate first-online prompt later.
    if (bobo::net::wifi::connected()) fontguide::markShown();
  }
  if (step_ == Step::Assistant && pendingRouteIndex_ >= 0)
    setRoute(static_cast<uint8_t>(kRoutes[pendingRouteIndex_]));
  go(static_cast<Step>(static_cast<uint8_t>(step_) + 1));
}

void OnboardingActivity::end() {
  // The guide does not end without the system font: back to its step.
  if (!sysfont::stepSatisfied()) {
    go(Step::Fonts);
    return;
  }
  onboarding::markDone();
  activityManager.goHome();
}

void OnboardingActivity::move(const int delta) {
  if (step_ == Step::Language) {
    setLanguage(std::clamp(languageIndex() + delta, 0, langui::kCount - 1));
  } else if (step_ == Step::Assistant) {
    RenderLock lock(*this);
    const int focused = pendingRouteIndex_ >= 0 ? pendingRouteIndex_ : routeIndex();
    pendingRouteIndex_ = std::clamp(focused + delta, 0, kRouteCount - 1);
    requestUpdate();
  } else if constexpr (buttonui::kEnabled) {
    if (step_ == Step::Connect) {
      RenderLock lock(*this);
      focusIndex_ = std::clamp(focusIndex_ + delta, 0, 2);
      requestUpdate();
    } else if (step_ == Step::Fonts && !fonts_.full) {
      RenderLock lock(*this);
      focusIndex_ = std::clamp(focusIndex_ + delta, 0, 1);
      requestUpdate();
    }
  }
}

void OnboardingActivity::setLanguage(const int index) {
  const Language language = langui::at(index);
  if (I18N.getLanguage() != language) {
    // As LanguageSelectActivity: the page in front changes language at once.
    {
      RenderLock lock(*this);
      I18N.setLanguage(language);
    }
    SETTINGS.language = static_cast<uint8_t>(language);
    SETTINGS.saveToFile();
  }
  requestUpdate();
}

void OnboardingActivity::setRoute(const uint8_t route) {
  {
    RenderLock lock(*this);
    pendingRouteIndex_ = -1;
  }
  if (voice::settings::chooseProvider(SETTINGS.aiVoiceRoute, route)) SETTINGS.saveToFile();
  requestUpdate();
}

void OnboardingActivity::openWifi() {
  startActivityForResult(makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput), [this](const ActivityResult&) {
    if constexpr (buttonui::kEnabled) {
      if (step_ == Step::Connect && wifiDone() && focusIndex_ == 0) {
        RenderLock lock(*this);
        focusIndex_ = bobocloud::status().bound ? 2 : 1;
      }
    }
    requestUpdate();
  });
}

void OnboardingActivity::openAccount() {
  startActivityForResult(makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput), [this](const ActivityResult&) {
    if constexpr (buttonui::kEnabled) {
      if (step_ == Step::Connect && bobocloud::status().bound && focusIndex_ == 1) {
        RenderLock lock(*this);
        focusIndex_ = 2;
      }
    }
    requestUpdate();
  });
}

void OnboardingActivity::openSystemFont() {
  startActivityForResult(
      makeUniqueNoThrow<SystemFontActivity>(renderer, mappedInput, SystemFontActivity::Mode::Onboarding, wantFull_),
      [this](const ActivityResult&) {
        refreshFonts();
        if (step_ == Step::Fonts && fonts_.satisfied) {
          // 完整版 is optional: a failed or stopped download does not hold the guide up
          // (it stays in the library).
          if (!fonts_.full) {
            RenderLock lock(*this);
            wantFull_ = false;
          }
          if (bobo::net::wifi::connected()) fontguide::markShown();
          go(Step::Assistant);
          return;
        }
        requestUpdate();
      });
}

void OnboardingActivity::refreshFonts() {
  FontsInfo info;
  fontInstalls_ = sysfont::installCount();
  sysfont::check(false);
  info.satisfied = sysfont::stepSatisfied();
  info.standard = sysfont::checkEdition(sysfont::Edition::Standard, false) == sysfont::State::Ok;
  info.full = sysfont::checkEdition(sysfont::Edition::Full, false) == sysfont::State::Ok;
  sysfont::Spec spec;
  if (sysfont::loadSpec(spec)) info.standardSize = sysfont::requiredBytes(spec);
  if (sysfont::loadFullSpec(spec)) info.fullSize = sysfont::requiredBytes(spec);
  RenderLock lock(*this);
  fonts_ = info;
}

void OnboardingActivity::render(RenderLock&&) {
  const Page p = pageOf(renderer);
  renderer.clearScreen();
  const int dot = static_cast<int>(step_) - 1;
  const char* next = tr(STR_GUIDE_NEXT);
  const char* skip = tr(STR_GUIDE_SKIP);
  switch (step_) {
    case Step::Language:
      skip = nullptr;
      drawLanguage(renderer, p, languageIndex());
      break;
    case Step::Welcome:
      drawWelcome(renderer, p);
      drawFrame(renderer, p, dot, tr(STR_GUIDE_WELCOME_TITLE),
                buttonui::kEnabled ? tr(STR_GUIDE_WELCOME_BODY)
                                   : (mappedInput.hasTouch() ? tr(STR_GUIDE_HOME_TOUCH) : tr(STR_GUIDE_HOME_KEYS)),
                tr(STR_GUIDE_START), skip);
      break;
    case Step::Key:
      drawKey(renderer, p);
      drawFrame(renderer, p, dot, bobo::input::caps().aiKey ? tr(STR_GUIDE_KEY_TITLE) : tr(STR_GUIDE_KEY_TITLE_NO_KEY),
                bobo::input::caps().aiKey ? tr(STR_GUIDE_KEY_BODY) : tr(STR_GUIDE_KEY_BODY_NO_KEY), next, skip);
      break;
    case Step::Capsule:
      drawCapsule(renderer, p);
      // Boards without an AI key (SiFli gyd7n6, Caps::aiKey false): the upper key held 0.5 s is the AI key's hold.
      drawFrame(renderer, p, dot, tr(STR_GUIDE_CAPSULE_TITLE),
                bobo::input::caps().aiKey ? tr(STR_GUIDE_CAPSULE_BODY) : tr(STR_GUIDE_CAPSULE_BODY_NO_KEY), next, skip);
      break;
    case Step::Apps:
      drawApps(renderer, p);
      drawFrame(renderer, p, dot, tr(STR_GUIDE_APPS_TITLE),
                bobo::input::caps().aiKey ? tr(STR_GUIDE_APPS_BODY) : tr(STR_GUIDE_APPS_BODY_NO_KEY), next, skip);
      break;
    case Step::Connect:
      skip = tr(STR_GUIDE_LATER);
      drawConnect(renderer, p, focusIndex_);
      drawFrame(renderer, p, dot, tr(STR_GUIDE_CONNECT_TITLE), tr(STR_GUIDE_CONNECT_BODY), next, skip);
      break;
    case Step::Fonts:
      skip = nullptr;
      drawFonts(renderer, p, fonts_, wantFull_, focusIndex_);
      drawFrame(renderer, p, dot, tr(STR_GUIDE_FONTS_TITLE), tr(STR_GUIDE_FONTS_BODY),
                fontsPending() ? tr(STR_GUIDE_FONTS_DOWNLOAD) : next, skip);
      break;
    case Step::Assistant:
      drawAssistant(renderer, p, pendingRouteIndex_ < 0 ? routeIndex() : pendingRouteIndex_);
      drawFrame(renderer, p, dot, tr(STR_GUIDE_AI_TITLE), tr(STR_GUIDE_AI_BODY), next, skip);
      break;
    case Step::Done:
      skip = nullptr;
      drawTips(renderer, p);
      drawFrame(renderer, p, dot, tr(STR_GUIDE_DONE_TITLE), tr(STR_GUIDE_DONE_BODY), tr(STR_GUIDE_DONE_START), skip);
      break;
  }
  // Where the chrome input is on (the AI-key pages), a tap on 跳过 must not
  // open the control center: the status-bar band leaves this rect alone.
  if (skip) {
    const Rect target = skipRect(renderer);
    HeaderActionTapTarget::set(target.x, target.y, target.width, target.height);
  } else {
    HeaderActionTapTarget::clear();
  }
  if constexpr (buttonui::kEnabled) {
    const bool hasNav = step_ == Step::Language || step_ == Step::Connect || step_ == Step::Assistant ||
                        (step_ == Step::Fonts && !fonts_.full);
    const char* confirm = step_ == Step::Done ? tr(STR_GUIDE_DONE_START) : tr(STR_SELECT);
    const auto labels =
        mappedInput.mapLabels(tr(STR_BACK), confirm, hasNav ? tr(STR_DIR_LEFT) : "", hasNav ? tr(STR_DIR_RIGHT) : "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(firstFrame_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  firstFrame_ = false;
}
