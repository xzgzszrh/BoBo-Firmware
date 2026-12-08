#include "NetworkModeSelectionActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiDensity.h"

namespace fui = freeink::ui;

namespace {
struct Tile {
  NetworkMode mode;
  StrId label;
  UIIcon icon;
};

// Grid order, three to a row. A tile's action value is its NetworkMode (a
// stable id, not the grid position).
constexpr Tile kTiles[NetworkModeSelectionActivity::MENU_ITEM_COUNT] = {
    {NetworkMode::JOIN_NETWORK, StrId::STR_JOIN_NETWORK, UIIcon::Wifi},
    {NetworkMode::CREATE_HOTSPOT, StrId::STR_CREATE_HOTSPOT, UIIcon::Hotspot},
#if FREEINK_CAP_USB_MSC
    {NetworkMode::USB_DRIVE, StrId::STR_USB_DRIVE, UIIcon::Usb},
#endif
};

// The tile glyph: the 32 px (S3) / 40 px (Plus) list icon drawn at exactly
// twice its size, so the nearest-neighbour scale keeps every stroke even.
constexpr int16_t kTileIconPx = static_cast<int16_t>(ui::kIconPx * 2);
constexpr int16_t kTileGap = ui::pick<int16_t>(12, 16);
constexpr int16_t kTilePadding = ui::pick<int16_t>(10, 12);
constexpr int16_t kIconLabelGap = ui::pick<int16_t>(8, 10);
}  // namespace

NetworkModeSelectionActivity::NetworkModeSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("NetworkModeSelection", renderer, mappedInput), UiAppHost(renderer) {}

void NetworkModeSelectionActivity::onEnter() {
  Activity::onEnter();
  selected_ = 0;
  topRow_ = 0;
  followFocus_ = true;
  // Button-only boards always show where Confirm goes. Touch boards show the
  // focus once a key is used: a black tile would otherwise read as "on".
  focusVisible_ = !mappedInput.hasTouch();
  resetUi();
  app.on(ACTION_TILE, &NetworkModeSelectionActivity::onTileEvent, this);
  app.setScreen(&NetworkModeSelectionActivity::screenTrampoline, this);
  requestUpdate();
}

void NetworkModeSelectionActivity::screenTrampoline(UiScreen& screen, void* user) {
  static_cast<NetworkModeSelectionActivity*>(user)->buildScreen(screen);
}

void NetworkModeSelectionActivity::onTileEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<NetworkModeSelectionActivity*>(user);
  for (int i = 0; i < MENU_ITEM_COUNT; ++i) {
    if (static_cast<int16_t>(kTiles[i].mode) == event.value) {
      self->activateIndex(i);
      return;
    }
  }
}

void NetworkModeSelectionActivity::activateIndex(const int index) {
  if (index < 0 || index >= MENU_ITEM_COUNT) return;
  // Selection leaves this screen; a lingering flash would gray an unrelated
  // element on the next render.
  app.clearTapFlash();
  selected_ = index;
  onModeSelected(kTiles[index].mode);
}

void NetworkModeSelectionActivity::moveFocus(const int index) {
  selected_ = std::clamp(index, 0, MENU_ITEM_COUNT - 1);
  focusVisible_ = true;
  followFocus_ = true;
  requestUpdate();
}

int NetworkModeSelectionActivity::horizontalTarget(const int step) const {
  return (selected_ + step + MENU_ITEM_COUNT) % MENU_ITEM_COUNT;
}

int NetworkModeSelectionActivity::verticalTarget(const int step) const {
  const int rows = rowCount();
  // A single row has nothing above or below it: Up/Down step through the row
  // instead, so the side keys alone reach every tile.
  if (rows <= 1) return horizontalTarget(step);
  const int column = selected_ % GRID_COLUMNS;
  const int row = (selected_ / GRID_COLUMNS + step + rows) % rows;
  // The last row may be short: land on its last tile.
  return std::min(row * GRID_COLUMNS + column, MENU_ITEM_COUNT - 1);
}

void NetworkModeSelectionActivity::loop() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Back)) {
    onCancel();
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm)) {
    if (focusVisible_) {
      activateIndex(selected_);
    } else {
      // Hidden focus (touch board): the first press shows where Confirm goes.
      moveFocus(selected_);
    }
    return;
  }

  // Touch goes through the FreeInkApp: render() registered the tile hit rects;
  // route the snapshot and let onTileEvent dispatch.
  const auto route = routeTouch(mappedInput);
  if (route.routed && app.invalidated()) requestUpdate();
  if (route) return;

  // Rows that do not fit scroll by a screenful; the focus stays put until a key
  // moves it (and pulls its row back into view).
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    const int page = std::max(1, visibleRows_);
    const int maxTop = std::max(0, rowCount() - page);
    const int top =
        std::clamp(topRow_ + (swipe == MappedInputManager::SwipeDir::Up ? page : -page), 0, maxTop);
    if (top != topRow_) {
      topRow_ = top;
      followFocus_ = false;
      requestUpdate();
    }
    return;
  }

  int target = -1;
  if (mappedInput.wasPressed(Button::Left)) {
    target = horizontalTarget(-1);
  } else if (mappedInput.wasPressed(Button::Right)) {
    target = horizontalTarget(1);
  } else if (mappedInput.wasPressed(Button::Up)) {
    target = verticalTarget(-1);
  } else if (mappedInput.wasPressed(Button::Down)) {
    target = verticalTarget(1);
  }
  if (target < 0) return;
  // A hidden focus first appears where it is, without moving.
  moveFocus(focusVisible_ ? target : selected_);
}

void NetworkModeSelectionActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_FILE_TRANSFER));
  renderUi();
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

void NetworkModeSelectionActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing),
                  static_cast<int16_t>(metrics.contentSidePadding),
                  static_cast<int16_t>(metrics.buttonHintsHeight + metrics.verticalSpacing),
                  static_cast<int16_t>(metrics.contentSidePadding)});
  const fui::Rect body = screen.body();
  const int16_t tileW = static_cast<int16_t>((body.width - kTileGap * (GRID_COLUMNS - 1)) / GRID_COLUMNS);
  if (tileW <= kTilePadding * 2 || body.height <= 0) return;

  // The short name sits centered under the icon. A name too wide for the tile
  // wraps to a second line, and then every tile reserves two lines so the
  // icons of a row stay level.
  fui::TextStyle labelStyle = theme.bodyText;
  labelStyle.align = fui::TextAlign::Center;
  labelStyle.maxLines = 2;
  const int16_t labelW = static_cast<int16_t>(tileW - kTilePadding * 2);
  const int16_t lineH = screen.target().lineHeight(labelStyle.font);
  int16_t labelLines = 1;
  for (const auto& tile : kTiles) {
    if (screen.target().measureText(labelStyle.font, I18N.get(tile.label), labelStyle).width > labelW) {
      labelLines = 2;
    }
  }
  const int16_t blockH = static_cast<int16_t>(kTileIconPx + kIconLabelGap + lineH * labelLines);
  // Square tiles, taller only when the icon and its name need it.
  const int16_t tileH = std::max<int16_t>(tileW, static_cast<int16_t>(blockH + kTilePadding * 2));
  const int16_t blockTop = static_cast<int16_t>((tileH - blockH) / 2);

  const int rows = rowCount();
  const int fit = std::max(1, (body.height + kTileGap) / (tileH + kTileGap));
  visibleRows_ = fit;
  if (followFocus_ && focusVisible_) {
    const int focusRow = selected_ / GRID_COLUMNS;
    if (focusRow < topRow_) topRow_ = focusRow;
    if (focusRow >= topRow_ + fit) topRow_ = focusRow - fit + 1;
  }
  topRow_ = std::clamp(topRow_, 0, std::max(0, rows - fit));

  // fui::tileGrid's 1-bit card in the theme's control radius: outlined, solid
  // black under the focus or a tap. The stock grid puts the label beside the
  // icon; these tiles stack a large icon over the name instead.
  const fui::StyleSet styles = fui::tileGridStyles(theme.controlRadius);
  for (int row = topRow_; row < rows && row < topRow_ + fit; ++row) {
    const auto y = static_cast<int16_t>(body.y + (row - topRow_) * (tileH + kTileGap));
    for (int column = 0; column < GRID_COLUMNS; ++column) {
      const int index = row * GRID_COLUMNS + column;
      if (index >= MENU_ITEM_COUNT) break;
      const Tile& tile = kTiles[index];
      const fui::Rect rect{static_cast<int16_t>(body.x + column * (tileW + kTileGap)), y, tileW, tileH};

      fui::ButtonProps props;
      props.icon = listIconFor(tile.icon, ui::kIconPx);
      props.iconSize = kTileIconPx;
      props.action = ACTION_TILE;
      props.value = static_cast<int16_t>(tile.mode);
      props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
      props.state = (focusVisible_ && index == selected_) ? fui::StateFocused : fui::StateNormal;
      props.styles = styles;
      props.minTouchSize = theme.minTouchSize;
      // The content box is the icon's own square at the top of the block, so
      // the button centers the icon there; the whole card stays the hit rect.
      props.padding = fui::Insets{blockTop, 0, static_cast<int16_t>(tileH - blockTop - kTileIconPx), 0};
      fui::button(screen.frame(), rect, props);

      // The name in the ink the card resolved to (white on a black card).
      const fui::State state = screen.frame().stateFor(props.action, props.value, props.state);
      const fui::Rect labelRect{static_cast<int16_t>(rect.x + kTilePadding),
                                static_cast<int16_t>(rect.y + blockTop + kTileIconPx + kIconLabelGap), labelW,
                                static_cast<int16_t>(lineH * labelLines)};
      screen.target().text(labelRect, I18N.get(tile.label),
                           fui::textStyleWithForeground(labelStyle, styles.resolve(state).foreground));
    }
  }
}

void NetworkModeSelectionActivity::onModeSelected(NetworkMode mode) {
  setResult(NetworkModeResult{mode});
  finish();
}

void NetworkModeSelectionActivity::onCancel() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}
