#include "AppsActivity.h"

#include <bobo/storage.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "HapticFeedback.h"
#include "AppUninstallActivity.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "components/AppIconUi.h"
#include "components/BraunKeys.h"
#include "components/MainTabBarHelper.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace {

namespace chrome = ui::chrome;

// Classic tiles: rounded squares with a UI_10 label.
constexpr int kTile = ui::pickPx(72, 100);
constexpr int kTileRadius = ui::pickPx(16, 22);
constexpr int kTileStroke = ui::pickPx(2, 3);
constexpr int kLabelGap = ui::pickPx(6, 8);
constexpr int kRowGap = ui::pickPx(14, 20);
// Braun keys: ET66 round keys with a SMALL label.
constexpr int kKeyLabelGap = ui::pickPx(8, 10);
constexpr int kKeyRowGap = ui::pickPx(23, 28);
constexpr int kDotsHeight = ui::pickPx(24, 30);
constexpr int kHeadingPad = ui::pickPx(14, 18);
// slotAt() result for the "nothing installed yet" band: opens the store.
constexpr int kStoreNote = -2;

// Braun header ornament: a speaker-grille plate filling the band's content
// row beside the title, like the grille beside a radio's dial.
void drawGrillePlate(const GfxRenderer& renderer, const ThemeMetrics& m, const char* title) {
  const int w = renderer.getScreenWidth();
  const int titleFont = uiScaleSpec().titleFontId;
  const int left = m.headerSidePadding + renderer.getTextWidth(titleFont, title) + chrome::kGrid * 3;
  const int right = w - m.headerSidePadding;
  const int height = chrome::kGrid * 3;
  if (right - left < height * 2) return;
  // The title sits on the band's middle, pushed down by half the status strip.
  const int centerY = m.topPadding + m.headerHeight / 2 + m.batteryBarHeight / 2;
  chrome::grille(renderer, Rect{left, centerY - height / 2, right - left, height}, true);
}

// The tile's source badge: 本地 (导入, side-load, dev push), 我的 (我的应用), none for the store.
const char* sourceBadge(const apps::AppInfo& app) {
  if (app.mineInstall) return tr(STR_APP_BADGE_MINE);
  if (app.localInstall) return tr(STR_APP_BADGE_LOCAL);
  if (app.light()) return tr(STR_LUA_BADGE_LIGHT);  // placeholder until a final design
  return nullptr;
}

}  // namespace

AppsActivity::AppsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Apps", renderer, mappedInput) {}

void AppsActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock stateLock;
    apps::registry().invalidate();  // pick up installs and removals made elsewhere
    loadIcons();
    layout();
    if (!mappedInput.hasTouch() && selected_ < 0 && appCount() > 0) selected_ = 0;
  }
  requestUpdate();
}

void AppsActivity::onExit() {
  icons_.clear();
  icons_.shrink_to_fit();
  pages_.clear();
  Activity::onExit();
}

size_t AppsActivity::appCount() const { return apps::registry().list().size(); }

size_t AppsActivity::builtinCount() const {
  const auto& list = apps::registry().list();
  return static_cast<size_t>(std::count_if(list.begin(), list.end(), [](const auto& a) { return !a.installed(); }));
}

AppsActivity::Grid AppsActivity::grid() const {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  Grid g{};
  g.top = m.topPadding + m.headerHeight + ui::pickPx(2, 4);
  const int barH = buttonui::kEnabled ? buttonui::kGuideBarHeight : MainTabBarHelper::TAB_BAR_HEIGHT;
  const int rise = buttonui::kEnabled ? 0 : MainTabs::orbRise;
  g.bottom = h - barH - rise - kDotsHeight;
  g.cols = w > h ? 6 : 4;
  g.x = m.contentSidePadding;
  g.cellW = (w - 2 * m.contentSidePadding) / g.cols;
  if (chrome::braun()) {
    g.tile = ui::keys::kAppKey;
    g.cellH = g.tile + kKeyLabelGap + renderer.getLineHeight(SMALL_FONT_ID) + kKeyRowGap;
  } else {
    g.tile = kTile;
    g.cellH = kTile + kLabelGap + renderer.getLineHeight(UI_10_FONT_ID) + kRowGap;
  }
  g.headerH = renderer.getLineHeight(SMALL_FONT_ID) + kHeadingPad;
  return g;
}

void AppsActivity::layout() {
  pages_.clear();
  const Grid g = grid();
  const int builtins = static_cast<int>(builtinCount());
  const int total = static_cast<int>(appCount());
  struct Item {
    Band band;
    int height;
  };
  std::vector<Item> items;
  items.reserve(8);
  const auto section = [&](const bool installed, const int first, const int count) {
    items.push_back({Band{Band::Kind::Heading, 0, first, count, installed}, g.headerH});
    if (count == 0) {
      items.push_back({Band{Band::Kind::Empty, 0, first, 0, installed}, g.cellH});
      return;
    }
    for (int i = 0; i < count; i += g.cols)
      items.push_back({Band{Band::Kind::Tiles, 0, first + i, std::min(g.cols, count - i), installed}, g.cellH});
  };
  section(false, 0, builtins);
  section(true, builtins, total - builtins);

  std::vector<Band> page;
  int y = g.top;
  for (size_t i = 0; i < items.size(); ++i) {
    // A heading keeps its first row with it.
    const bool heading = items[i].band.kind == Band::Kind::Heading;
    const int need = items[i].height + (heading && i + 1 < items.size() ? items[i + 1].height : 0);
    if (!page.empty() && y + need > g.bottom) {
      pages_.push_back(std::move(page));
      page.clear();
      y = g.top;
    }
    Band band = items[i].band;
    band.y = y;
    page.push_back(band);
    y += items[i].height;
  }
  if (!page.empty()) pages_.push_back(std::move(page));
  if (pages_.empty()) pages_.emplace_back();
  page_ = std::min(page_, pages_.size() - 1);
}

int AppsActivity::pageOf(const size_t index) const {
  for (size_t p = 0; p < pages_.size(); ++p)
    for (const Band& b : pages_[p])
      if (b.kind == Band::Kind::Tiles && static_cast<int>(index) >= b.first &&
          static_cast<int>(index) < b.first + b.count)
        return static_cast<int>(p);
  return 0;
}

int AppsActivity::slotAt(const int x, const int y) const {
  if (page_ >= pages_.size()) return -1;
  const Grid g = grid();
  for (const Band& b : pages_[page_]) {
    if (y < b.y || y >= b.y + (b.kind == Band::Kind::Heading ? g.headerH : g.cellH)) continue;
    if (b.kind == Band::Kind::Empty) return kStoreNote;
    if (b.kind != Band::Kind::Tiles || x < g.x) return -1;
    const int col = (x - g.x) / g.cellW;
    return col < b.count ? b.first + col : -1;
  }
  return -1;
}

void AppsActivity::loadIcons() {
  const auto& list = apps::registry().list();
  icons_.assign(list.size(), {});
  for (size_t i = 0; i < list.size(); ++i) {
    appicon::Bitmap icon;
    if (!list[i].hasIcon || !appicon::loadIcon(list[i].id, kTile, icon)) continue;
    icons_[i].w = icon.w;
    icons_[i].h = icon.h;
    icons_[i].bits = std::move(icon.bits);
  }
}

void AppsActivity::showPage(const size_t page) {
  if (page >= pages_.size() || page == page_) return;
  page_ = page;
  selected_ = -1;
  if (!mappedInput.hasTouch()) {
    for (const Band& b : pages_[page_]) {
      if (b.kind == Band::Kind::Tiles && b.count > 0) {
        selected_ = b.first;
        break;
      }
    }
  }
  requestUpdate();
}

void AppsActivity::launch(const size_t index) {
  const auto& list = apps::registry().list();
  if (index >= list.size()) return;
  auto screen = apps::makeAppActivity(list[index], renderer, mappedInput);
  if (!screen) return;
  startActivityForResult(std::move(screen), [this](const ActivityResult&) {
    RenderLock stateLock;  // result handlers run unlocked; render() reads the registry
    // The store or an app's own screen may have installed or removed apps.
    apps::registry().invalidate();
    loadIcons();
    layout();
    requestUpdate();
  });
}

void AppsActivity::confirmUninstall(const size_t index) {
  const auto& app = apps::registry().list()[index];
  if (!app.installed()) return;
  const std::string id = app.id;
  auto confirm = makeUniqueNoThrow<AppUninstallActivity>(renderer, mappedInput, id, app.label());
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this](const ActivityResult&) {
    RenderLock stateLock;
    loadIcons();
    layout();
    selected_ = (!mappedInput.hasTouch() && appCount() > 0) ? 0 : -1;
    requestUpdate();
  });
}

void AppsActivity::loop() {
  RenderLock stateLock;  // render() reads the registry, icons_ and pages_
  const int count = static_cast<int>(appCount());
  int x = 0, y = 0;
  if (mappedInput.wasScreenLongPress(x, y)) {
    const int index = slotAt(x, y);
    if (index >= 0) {
      haptic_feedback::touchAction(true);
      confirmUninstall(static_cast<size_t>(index));
    }
    return;
  }
  if (mappedInput.wasScreenTapped(x, y)) {
    if (MainTabBarHelper::handleTouch(x, y, renderer, MainTab::Apps)) return;
    const int index = slotAt(x, y);
    if (index == kStoreNote) {
      if (const apps::AppInfo* store = apps::registry().find("store")) {
        const auto& list = apps::registry().list();
        haptic_feedback::touchAction();
        launch(static_cast<size_t>(store - list.data()));
      }
    } else if (index >= 0) {
      haptic_feedback::touchAction();
      launch(static_cast<size_t>(index));
    }
    return;
  }
  switch (mappedInput.wasSwipe()) {
    case MappedInputManager::SwipeDir::Left:
      showPage(page_ + 1);
      return;
    case MappedInputManager::SwipeDir::Right:
      if (page_ > 0) showPage(page_ - 1);
      return;
    default:
      break;
  }
  if constexpr (buttonui::kEnabled) {
    using Button = MappedInputManager::Button;
    navigator_.onPressAndContinuous({Button::Right}, [&] {
      if (count == 0) return;
      selected_ = selected_ < 0 ? 0 : (selected_ + 1) % count;
      page_ = static_cast<size_t>(pageOf(static_cast<size_t>(selected_)));
      requestUpdate();
    });
    navigator_.onPressAndContinuous({Button::Left}, [&] {
      if (count == 0) return;
      selected_ = selected_ <= 0 ? count - 1 : selected_ - 1;
      page_ = static_cast<size_t>(pageOf(static_cast<size_t>(selected_)));
      requestUpdate();
    });
    if (mappedInput.wasReleased(Button::PageForward)) showPage(page_ + 1);
    if (mappedInput.wasReleased(Button::PageBack) && page_ > 0) showPage(page_ - 1);
    if (mappedInput.wasLongPressed(Button::Confirm, 600) && selected_ >= 0) {
      mappedInput.swallowRelease(Button::Confirm);
      confirmUninstall(static_cast<size_t>(selected_));
      return;
    }
    if (mappedInput.wasReleased(Button::Confirm) && selected_ >= 0) launch(static_cast<size_t>(selected_));
    if (mappedInput.wasReleased(Button::Back)) activityManager.goHome();
    return;
  }
  navigator_.onNext([&] {
    if (count == 0) return;
    selected_ = selected_ < 0 ? 0 : std::min(selected_ + 1, count - 1);
    page_ = static_cast<size_t>(pageOf(static_cast<size_t>(selected_)));
    requestUpdate();
  });
  navigator_.onPrevious([&] {
    if (count == 0) return;
    selected_ = selected_ < 0 ? 0 : std::max(selected_ - 1, 0);
    page_ = static_cast<size_t>(pageOf(static_cast<size_t>(selected_)));
    requestUpdate();
  });
  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) showPage(page_ + 1);
  if (mappedInput.wasReleased(MappedInputManager::Button::Left) && page_ > 0) showPage(page_ - 1);
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && selected_ >= 0)
    launch(static_cast<size_t>(selected_));
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) activityManager.goHome();
}

void AppsActivity::drawTile(const size_t index, const int x, const int y, const Grid& g, const bool focused) {
  const auto& app = apps::registry().list()[index];
  const freeink::Icon* glyph = appicon::builtinGlyph(app.builtin);
  const LoadedIcon* loaded = index < icons_.size() && !icons_[index].bits.empty() ? &icons_[index] : nullptr;

  if (chrome::braun()) {
    // ET66 round key: the cursor fills it black and the icon turns white.
    ui::keys::Face face;
    char letter[8];
    if (glyph) {
      face.icon = glyph;
    } else if (loaded) {
      face.bits = loaded->bits.data();
      face.bitsW = loaded->w;
      face.bitsH = loaded->h;
    } else {
      appicon::firstChar(app.label(), letter);
      face.text = letter;
      face.textFont = UI_12_FONT_ID;
    }
    const int cx = x + g.cellW / 2;
    ui::keys::roundKey(renderer, cx, y + g.tile / 2, g.tile, face, focused);
    ui::keys::label(renderer, cx, y + g.tile + kKeyLabelGap, g.cellW - ui::pickPx(6, 8), app.label());
    if (const char* badge = sourceBadge(app)) drawSourceBadge(badge, cx + g.tile / 2, y);
    return;
  }

  const int tx = x + (g.cellW - g.tile) / 2;
  if (focused)
    renderer.fillRoundedRect(tx, y, g.tile, g.tile, kTileRadius, Color::Black);
  else
    renderer.drawRoundedRect(tx, y, g.tile, g.tile, kTileStroke, kTileRadius, true);

  if (glyph) {
    ui::keys::drawBits(renderer, glyph->bits, glyph->w, glyph->h, tx + (g.tile - glyph->w) / 2,
                       y + (g.tile - glyph->h) / 2, !focused);
  } else if (loaded) {
    ui::keys::drawBits(renderer, loaded->bits.data(), loaded->w, loaded->h, tx + (g.tile - loaded->w) / 2,
                       y + (g.tile - loaded->h) / 2, !focused);
  } else {
    char letter[8];
    appicon::firstChar(app.label(), letter);
    const int lw = renderer.getTextWidth(UI_12_FONT_ID, letter, EpdFontFamily::BOLD);
    const int lh = renderer.getLineHeight(UI_12_FONT_ID);
    renderer.drawText(UI_12_FONT_ID, tx + (g.tile - lw) / 2, y + (g.tile - lh) / 2, letter, !focused,
                      EpdFontFamily::BOLD);
  }

  const std::string label = renderer.truncatedText(UI_10_FONT_ID, app.label(), g.cellW - ui::pickPx(6, 8));
  const int labelW = renderer.getTextWidth(UI_10_FONT_ID, label.c_str());
  renderer.drawText(UI_10_FONT_ID, x + (g.cellW - labelW) / 2, y + g.tile + kLabelGap, label.c_str());
  if (const char* badge = sourceBadge(app)) drawSourceBadge(badge, tx + g.tile, y);
}

// 本地 / 我的: a small solid pill on the tile's top-right corner for apps
// installed from 导入, a side-load or the dev protocol, or from the store's
// 我的应用 (the account's own upload): neither went through store review.
void AppsActivity::drawSourceBadge(const char* text, const int right, const int top) {
  const int h = renderer.getLineHeight(SMALL_FONT_ID) + ui::pickPx(2, 4);
  // chrome::pill keeps kGrid on each side of its label: any less and it cuts the word to "本…".
  const int w = renderer.getTextWidth(SMALL_FONT_ID, text) + chrome::kGrid * 2;
  const ::Rect badge{right - w + ui::pickPx(6, 8), top - ui::pickPx(4, 6), w, h};
  renderer.fillRoundedRect(badge.x - 2, badge.y - 2, badge.width + 4, badge.height + 4, (badge.height + 4) / 2,
                           Color::White);
  chrome::pill(renderer, badge, SMALL_FONT_ID, text, true);
}

void AppsActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_TAB_APPS), nullptr, false);
  if (chrome::braun()) drawGrillePlate(renderer, m, tr(STR_TAB_APPS));

  const Grid g = grid();
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int builtins = static_cast<int>(builtinCount());
  const int installed = static_cast<int>(appCount()) - builtins;
  // Classic headings line up with the tiles; Braun ones with the header's column
  // (a round key's edge is no line to align to).
  const int inset = chrome::braun() ? 0 : (g.cellW - g.tile) / 2;
  if (page_ < pages_.size()) {
    for (const Band& b : pages_[page_]) {
      switch (b.kind) {
        case Band::Kind::Heading: {
          // Section label, its count, and a rule out to the edge.
          char label[64];
          snprintf(label, sizeof(label), "%s  %d", b.installed ? tr(STR_APPS_INSTALLED) : tr(STR_APPS_BUILTIN),
                   b.installed ? installed : builtins);
          const int ly = b.y + (g.headerH - smallH) / 2;
          const int lx = g.x + inset;
          chrome::sectionLabel(renderer, lx, ly, label);
          const int ruleX = lx + chrome::sectionLabelWidth(renderer, label) + chrome::kGrid;
          chrome::rule(renderer, ruleX, ly + smallH / 2, w - g.x - inset - ruleX);
          break;
        }
        case Band::Kind::Tiles:
          for (int i = 0; i < b.count; ++i) {
            const size_t index = static_cast<size_t>(b.first + i);
            const bool focused = selected_ == static_cast<int>(index) && !mappedInput.hasTouch();
            drawTile(index, g.x + i * g.cellW, b.y, g, focused);
          }
          break;
        case Band::Kind::Empty: {
          const Rect box{g.x + inset, b.y, w - (g.x + inset) * 2, g.tile};
          renderer.drawRoundedRect(box.x, box.y, box.width, box.height, chrome::kHairline, chrome::kCardRadius, true);
          const char* note = tr(STR_APPS_NONE_INSTALLED);
          const int textX = box.x + chrome::kGrid * 2;
          const int textW = box.width - chrome::kGrid * 4 - chrome::kChevronWidth;
          const std::string text = renderer.truncatedText(UI_10_FONT_ID, note, textW);
          renderer.drawText(UI_10_FONT_ID, textX, chrome::textTop(renderer, UI_10_FONT_ID, box.y, box.height),
                            text.c_str());
          chrome::chevron(renderer, box.x + box.width - chrome::kGrid * 2, box.y + box.height / 2);
          break;
        }
      }
    }
  }

  const int barH = buttonui::kEnabled ? buttonui::kGuideBarHeight : MainTabBarHelper::TAB_BAR_HEIGHT;
  const int rise = buttonui::kEnabled ? 0 : MainTabs::orbRise;
  const int dotsY = renderer.getScreenHeight() - barH - rise - kDotsHeight;
  chrome::pageDots(renderer, Rect{0, dotsY, w, kDotsHeight}, static_cast<int>(pages_.size()), static_cast<int>(page_));
  MainTabBarHelper::drawBottomBar(renderer, MainTab::Apps);
  if constexpr (buttonui::kEnabled) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
