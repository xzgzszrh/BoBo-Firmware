// WifiSelectionActivity rendering: every state's content (the network list,
// the save/forget prompts, the scanning / connecting / failed screens with
// their touch buttons) is built through the UiAppHost app, under the GUI
// header and the MAC sub-band.
#include <GfxRenderer.h>
#include <bobo/time.h>
#include <I18n.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include "MappedInputManager.h"
#include "WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace fui = freeink::ui;

namespace {

// Row glyphs, generated at compile time into flash (BW1: set bit = ink): four
// signal bars rising left to right, the lit ones solid and the rest outlined,
// and a padlock beside them for a network that needs a password; "+" for the
// hidden-network row. One square for every row, so all names start at one x.
namespace glyph {
constexpr int kPx = ui::pick(36, 44);
constexpr int kStride = (kPx + 7) / 8;
constexpr int kBarW = ui::pick(4, 5);
constexpr int kBarGap = 2;
constexpr int kBarsH = ui::pick(24, 30);
constexpr int kOutline = ui::pick(1, 2);
constexpr int kStroke = 2;
constexpr int kLockGap = 3;
constexpr int kLockW = ui::pick(10, 13);
constexpr int kLockBodyH = ui::pick(9, 11);
constexpr int kShackleH = ui::pick(7, 8);
constexpr int kShackleInset = 2;
constexpr int kPlusArm = ui::pick(18, 22);
constexpr int kPlusStroke = ui::pick(3, 4);
constexpr int kTop = (kPx - kBarsH) / 2;
constexpr int kBottom = kTop + kBarsH;  // exclusive
constexpr int kBarsW = 4 * kBarW + 3 * kBarGap;
static_assert(kBarsW + kLockGap + kLockW <= kPx, "the padlock must fit beside the bars");

using Bits = std::array<uint8_t, kStride * kPx>;

constexpr void fill(Bits& bits, const int x, const int y, const int w, const int h) {
  for (int row = y; row < y + h; ++row) {
    for (int col = x; col < x + w; ++col) {
      if (row < 0 || row >= kPx || col < 0 || col >= kPx) continue;
      const int at = row * kStride + col / 8;
      bits[at] = static_cast<uint8_t>(bits[at] | (0x80 >> (col % 8)));
    }
  }
}

constexpr void outline(Bits& bits, const int x, const int y, const int w, const int h, const int t) {
  fill(bits, x, y, w, t);
  fill(bits, x, y + h - t, w, t);
  fill(bits, x, y, t, h);
  fill(bits, x + w - t, y, t, h);
}

constexpr Bits signal(const int level, const bool lock) {
  Bits bits{};
  for (int i = 0; i < 4; ++i) {
    const int h = kBarsH * (i + 1) / 4;
    const int x = i * (kBarW + kBarGap);
    if (i < level) {
      fill(bits, x, kBottom - h, kBarW, h);
    } else {
      outline(bits, x, kBottom - h, kBarW, h, kOutline);
    }
  }
  if (lock) {
    const int x = kBarsW + kLockGap;
    const int bodyTop = kBottom - kLockBodyH;
    fill(bits, x, bodyTop, kLockW, kLockBodyH);
    // The shackle: an arch narrower than the body, standing on it.
    const int shackleX = x + kShackleInset;
    const int shackleW = kLockW - kShackleInset * 2;
    const int shackleTop = bodyTop - kShackleH;
    fill(bits, shackleX, shackleTop, shackleW, kStroke);
    fill(bits, shackleX, shackleTop, kStroke, kShackleH);
    fill(bits, shackleX + shackleW - kStroke, shackleTop, kStroke, kShackleH);
  }
  return bits;
}

constexpr Bits plus() {
  Bits bits{};
  const int cx = kBarsW / 2;
  const int cy = (kTop + kBottom) / 2;
  fill(bits, cx - kPlusArm / 2, cy - kPlusStroke / 2, kPlusArm, kPlusStroke);
  fill(bits, cx - kPlusStroke / 2, cy - kPlusArm / 2, kPlusStroke, kPlusArm);
  return bits;
}

// [level - 1] open, [4 + level - 1] with the padlock, [8] the "+".
constexpr std::array<Bits, 9> kGlyphs = {signal(1, false), signal(2, false), signal(3, false), signal(4, false),
                                         signal(1, true),  signal(2, true),  signal(3, true),  signal(4, true),
                                         plus()};
constexpr size_t kPlusGlyph = 8;
}  // namespace glyph

fui::BitmapRef glyphRef(const size_t index) {
  fui::BitmapRef ref;
  ref.data = glyph::kGlyphs[index].data();
  ref.width = static_cast<uint16_t>(glyph::kPx);
  ref.height = static_cast<uint16_t>(glyph::kPx);
  ref.format = fui::BitmapFormat::BW1;
  return ref;
}

// Bars lit for a signal: 4 at -55 dBm and stronger, 1 below -78 dBm.
int signalLevel(const int32_t rssi) {
  if (rssi >= -55) return 4;
  if (rssi >= -67) return 3;
  if (rssi >= -78) return 2;
  return 1;
}

}  // namespace

void WifiSelectionActivity::render(RenderLock&&) {
  // Don't render if we're in a keyboard-entry state - we're just transitioning
  // from the keyboard subactivity back to the main activity
  if (state == WifiSelectionState::PASSWORD_ENTRY || state == WifiSelectionState::HIDDEN_SSID_ENTRY) {
    return;
  }

  renderer.clearScreen();

  auto& theme = UITheme::getInstance();
  auto metrics = theme.getMetrics();
  Rect screen = theme.getScreenSafeArea(renderer, true, false);

  if (cellularMode) {
    GUI.drawHeader(renderer, Rect{screen.x, screen.y + metrics.topPadding, screen.width, metrics.headerHeight},
                   tr(STR_WIFI_NETWORKS));
    const int pad = metrics.contentSidePadding;
    UITheme::drawCenteredWrappedText(renderer, Rect{screen.x + pad, screen.y, screen.width - pad * 2, screen.height},
                                     UI_10_FONT_ID, tr(STR_CELL_LAN_ONLY), 3);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    renderer.displayBuffer();
    return;
  }

  // Draw header. The network count only means something once the list is up.
  // STR_NETWORKS_FOUND is ~37 bytes once the Arabic translation is substituted,
  // so 32 truncated it. See ClockSyncActivity for the same class of bug.
  char countStr[64] = "";
  if (state == WifiSelectionState::NETWORK_LIST) {
    snprintf(countStr, sizeof(countStr), tr(STR_NETWORKS_FOUND), realNetworkCount);
  }
  GUI.drawHeader(renderer, Rect{screen.x, screen.y + metrics.topPadding, screen.width, metrics.headerHeight},
                 tr(STR_WIFI_NETWORKS), countStr[0] ? countStr : nullptr);
  GUI.drawSubHeader(
      renderer,
      Rect{screen.x, screen.y + metrics.topPadding + metrics.headerHeight, screen.width, metrics.tabBarHeight},
      cachedMacAddress.c_str());

  // The app's screen builder draws the state's content (and its touch buttons).
  renderUi();
  drawButtonHintsForState();

  renderer.displayBuffer();
}

void WifiSelectionActivity::drawButtonHintsForState() {
  const char* back = tr(STR_BACK);
  const char* confirm = "";
  const char* previous = "";
  const char* next = "";
  switch (state) {
    case WifiSelectionState::NETWORK_LIST: {
      const bool saved = selectedNetworkIndex < networks.size() && networks[selectedNetworkIndex].hasSavedPassword;
      confirm = tr(STR_CONNECT);
      previous = saved ? tr(STR_FORGET_BUTTON) : "";
      next = tr(STR_WIFI_RESCAN);
      break;
    }
    case WifiSelectionState::SCANNING:
      if (autoConnecting) {
        back = tr(STR_CANCEL);
        confirm = tr(STR_SHOW_NETWORKS);
      }
      break;
    case WifiSelectionState::AUTO_CONNECTING:
      back = tr(STR_CANCEL);
      confirm = tr(STR_SHOW_NETWORKS);
      break;
    case WifiSelectionState::CONNECTING:
      back = tr(STR_CANCEL);
      break;
    case WifiSelectionState::CONNECTION_FAILED:
      confirm = retryNeedsPassword() ? tr(STR_WIFI_REENTER_PASSWORD) : tr(STR_RETRY);
      break;
    case WifiSelectionState::SAVE_PROMPT:
    case WifiSelectionState::FORGET_PROMPT:
      back = state == WifiSelectionState::SAVE_PROMPT ? tr(STR_CANCEL) : tr(STR_BACK);
      confirm = tr(STR_SELECT);
      previous = tr(STR_DIR_LEFT);
      next = tr(STR_DIR_RIGHT);
      break;
    default:
      break;
  }
  const auto labels = mappedInput.mapLabels(back, confirm, previous, next);
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void WifiSelectionActivity::listScreen(UiScreen& screen, void* user) {
  static_cast<WifiSelectionActivity*>(user)->buildListScreen(screen);
}

void WifiSelectionActivity::buildListScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  // Content below the header + MAC sub-band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight +
                           metrics.verticalSpacing),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height) + metrics.verticalSpacing),
      static_cast<int16_t>(safe.x)});

  switch (state) {
    case WifiSelectionState::SAVE_PROMPT:
    case WifiSelectionState::FORGET_PROMPT:
      buildPromptDialog(screen);
      return;
    case WifiSelectionState::NETWORK_LIST:
      buildNetworkList(screen);
      return;
    case WifiSelectionState::SCANNING:
    case WifiSelectionState::AUTO_CONNECTING:
    case WifiSelectionState::CONNECTING:
    case WifiSelectionState::CONNECTION_FAILED:
      buildStatusScreen(screen);
      return;
    default:
      return;
  }
}

// Derives networkRowItems from `networks`. Called (under the RenderLock)
// whenever `networks` changes, so buildNetworkList() reuses the rows on every
// repaint.
void WifiSelectionActivity::rebuildNetworkRowItems() {
  networkRowItems.clear();
  networkRowItems.reserve(networks.size());
  hasSavedNetwork = false;
  for (size_t i = 0; i < networks.size(); i++) {
    const auto& network = networks[i];
    fui::ListItem item;
    if (network.isHiddenPlaceholder) {
      item.label = tr(STR_ADD_HIDDEN_NETWORK);
      item.icon = glyphRef(glyph::kPlusGlyph);
    } else {
      item.label = network.ssid.c_str();
      const int level = signalLevel(network.rssi);
      item.icon = glyphRef(static_cast<size_t>(level - 1 + (network.isEncrypted ? 4 : 0)));
      // The live link, else a saved network, carries a tag on the right.
      if (network.isConnected) {
        item.value = tr(STR_WIFI_TAG_CONNECTED);
      } else if (network.hasSavedPassword) {
        item.value = tr(STR_WIFI_TAG_SAVED);
      }
      hasSavedNetwork = hasSavedNetwork || network.hasSavedPassword;
    }
    item.actionValue = static_cast<int16_t>(i);
    networkRowItems.push_back(item);
  }
}

void WifiSelectionActivity::buildNetworkList(UiScreen& screen) {
  const auto& theme = screen.theme();
  const int16_t pad = static_cast<int16_t>(UITheme::getInstance().getMetrics().contentSidePadding);

  if (mappedInput.hasTouch()) {
    // No Right key to rescan with on a touch board: a button at the bottom, and
    // above it how to forget a saved network.
    const int16_t buttonH = std::max(theme.rowHeight, theme.minTouchSize);
    const fui::Rect band = screen.takeBottom(buttonH, theme.spaceMd);
    const int16_t buttonW = static_cast<int16_t>(band.width / 2);
    fui::ButtonProps scan;
    scan.label = tr(STR_WIFI_RESCAN);
    scan.action = ACTION_SCAN;
    scan.inputMask = fui::InputTouch;
    screen.button(scan, fui::Rect{static_cast<int16_t>(band.x + (band.width - buttonW) / 2), band.y, buttonW,
                                  band.height});
    if (hasSavedNetwork) {
      fui::TextStyle hint = theme.smallText;
      hint.align = fui::TextAlign::Center;
      const fui::Rect line = screen.takeBottom(screen.target().lineHeight(hint.font), theme.spaceSm);
      screen.target().text(line, tr(STR_WIFI_LONG_PRESS_FORGET), hint);
    }
  }

  // Above the rows: why a saved network was not joined, or why nothing is listed.
  const bool empty = realNetworkCount == 0;
  const char* notice = nullptr;
  if (!listNotice.empty()) {
    notice = listNotice.c_str();
  } else if (empty) {
    notice = scanFailed ? tr(STR_WIFI_SCAN_FAILED) : tr(STR_NO_NETWORKS);
  }
  if (notice) {
    fui::TextStyle style = empty && listNotice.empty() ? theme.bodyText : theme.smallText;
    style.align = fui::TextAlign::Center;
    style.maxLines = 3;
    const int16_t width = static_cast<int16_t>(std::max(0, screen.body().width - pad * 2));
    const fui::Size size = fui::measureWrappedText(screen.target(), notice, style, width);
    const int16_t height = std::max<int16_t>(size.height, screen.target().lineHeight(style.font));
    const fui::Rect band = screen.takeTop(height, theme.spaceMd);
    screen.target().text(fui::Rect{static_cast<int16_t>(band.x + pad), band.y, width, band.height}, notice, style);
  }

  if (networkRowItems.empty()) return;

  // networkRowItems are built once per scan (see rebuildNetworkRowItems()) and
  // reused here on every repaint.
  fui::ListProps props;
  props.items = networkRowItems.data();
  props.count = static_cast<uint16_t>(networkRowItems.size());
  props.action = ACTION_ROW;
  // Tap opens; long-press a saved network forgets it (physical buttons stay in loop()).
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.valueInset = 8;  // air between the 已连接 / 已保存 tag and the row edge
  // Long SSIDs grow their row to a second line; the trailing value is just a
  // short tag, so skip the balanced 60%-band wrap cap.
  props.labelText = theme.bodyText;
  props.labelText.maxLines = 2;
  props.balanceWrappedLabelWithValue = false;
  listNav.selected = static_cast<int>(selectedNetworkIndex);
  props.partialTrailingRow = true;
  screen.syncListViewport(listNav, props, static_cast<int>(networks.size()));
  screen.list(props);
}

void WifiSelectionActivity::buildStatusScreen(UiScreen& screen) {
  const auto& theme = screen.theme();

  if (mappedInput.hasTouch()) {
    // Touch boards draw no button hints: the actions go on screen, bottom up.
    struct Action {
      const char* label;
      int16_t value;
      bool primary;
    };
    Action actions[2]{};
    int count = 0;
    switch (state) {
      case WifiSelectionState::SCANNING:
        if (autoConnecting) actions[count++] = Action{tr(STR_SHOW_NETWORKS), STATUS_SHOW_LIST, false};
        break;
      case WifiSelectionState::AUTO_CONNECTING:
        actions[count++] = Action{tr(STR_SHOW_NETWORKS), STATUS_SHOW_LIST, false};
        break;
      case WifiSelectionState::CONNECTING:
        actions[count++] = Action{tr(STR_CANCEL), STATUS_CANCEL_JOIN, false};
        break;
      case WifiSelectionState::CONNECTION_FAILED:
        actions[count++] = Action{retryNeedsPassword() ? tr(STR_WIFI_REENTER_PASSWORD) : tr(STR_RETRY), STATUS_RETRY,
                                  true};
        actions[count++] = Action{tr(STR_WIFI_BACK_TO_LIST), STATUS_BACK_TO_LIST, false};
        break;
      default:
        break;
    }
    const int16_t buttonH = std::max(theme.rowHeight, theme.minTouchSize);
    const int16_t buttonW = static_cast<int16_t>(screen.body().width * 2 / 3);
    // takeBottom() stacks upwards: the first action ends up on top.
    for (int i = count - 1; i >= 0; --i) {
      const fui::Rect band = screen.takeBottom(buttonH, theme.spaceMd);
      fui::ButtonProps props;
      props.label = actions[i].label;
      props.action = ACTION_STATUS;
      props.value = actions[i].value;
      props.inputMask = fui::InputTouch;
      // The primary action is the filled one.
      props.state = actions[i].primary ? fui::StateSelected : fui::StateNormal;
      screen.button(props, fui::Rect{static_cast<int16_t>(band.x + (band.width - buttonW) / 2), band.y, buttonW,
                                     band.height});
    }
  }

  // The message, centered in what is left: what is happening (or went wrong),
  // the network, the step or the reason, and for a join a progress bar.
  const char* title = nullptr;
  const char* ssid = nullptr;
  const char* detail = nullptr;
  bool progress = false;
  fui::TextStyle detailStyle = theme.smallText;
  switch (state) {
    case WifiSelectionState::SCANNING:
      title = autoConnecting ? tr(STR_FINDING_SAVED_WIFI) : tr(STR_SCANNING);
      detail = tr(STR_WIFI_SCAN_DETAIL);
      break;
    case WifiSelectionState::AUTO_CONNECTING:
    case WifiSelectionState::CONNECTING:
      title = state == WifiSelectionState::AUTO_CONNECTING ? tr(STR_CONNECTING_SAVED_WIFI) : tr(STR_CONNECTING);
      ssid = selectedSSID.c_str();
      detail = joinAssociated ? tr(STR_WIFI_STAGE_IP) : tr(STR_WIFI_STAGE_JOINING);
      progress = true;
      break;
    case WifiSelectionState::CONNECTION_FAILED:
      title = tr(STR_CONNECTION_FAILED);
      ssid = selectedSSID.c_str();
      detail = connectionError.c_str();
      detailStyle = theme.bodyText;  // the reason is the point of this screen
      break;
    default:
      return;
  }

  const fui::Rect body = screen.body();
  const int16_t pad = static_cast<int16_t>(UITheme::getInstance().getMetrics().contentSidePadding);
  const int16_t width = static_cast<int16_t>(body.width - pad * 2);
  if (width <= 0 || body.height <= 0) return;
  auto& target = screen.target();

  fui::TextStyle titleStyle = theme.titleText;
  titleStyle.bold = true;
  titleStyle.align = fui::TextAlign::Center;
  titleStyle.maxLines = 2;
  fui::TextStyle ssidStyle = theme.bodyText;
  ssidStyle.align = fui::TextAlign::Center;
  ssidStyle.maxLines = 2;
  detailStyle.align = fui::TextAlign::Center;
  detailStyle.maxLines = 4;

  const fui::Size titleSize = fui::measureWrappedText(target, title, titleStyle, width);
  const fui::Size ssidSize =
      ssid && ssid[0] ? fui::measureWrappedText(target, ssid, ssidStyle, width) : fui::Size{0, 0};
  const fui::Size detailSize =
      detail && detail[0] ? fui::measureWrappedText(target, detail, detailStyle, width) : fui::Size{0, 0};
  const int16_t gap = theme.spaceMd;
  const int barH = ui::pick(10, 12);
  const int barW = width * 2 / 3;

  int total = titleSize.height;
  if (ssidSize.height > 0) total += gap + ssidSize.height;
  if (detailSize.height > 0) total += gap + detailSize.height;
  if (progress) total += gap * 2 + barH;
  int y = body.y + std::max(0, (body.height - total) / 2);
  const auto x = static_cast<int16_t>(body.x + pad);

  target.text(fui::Rect{x, static_cast<int16_t>(y), width, titleSize.height}, title, titleStyle);
  y += titleSize.height;
  if (ssidSize.height > 0) {
    y += gap;
    target.text(fui::Rect{x, static_cast<int16_t>(y), width, ssidSize.height}, ssid, ssidStyle);
    y += ssidSize.height;
  }
  if (detailSize.height > 0) {
    y += gap;
    target.text(fui::Rect{x, static_cast<int16_t>(y), width, detailSize.height}, detail, detailStyle);
    y += detailSize.height;
  }
  if (progress) {
    // Time spent against the join's limit: it fills up to the timeout.
    y += gap * 2;
    const unsigned long limit = joinTimeoutMs();
    const unsigned long elapsed = std::min(limit, static_cast<unsigned long>(bobo::time::millis() - connectionStartTime));
    const int percent = limit > 0 ? static_cast<int>(elapsed * 100 / limit) : 0;
    ui::chrome::progressTrack(renderer, Rect{x + (width - barW) / 2, y, barW, barH}, percent);
  }
}

void WifiSelectionActivity::buildPromptDialog(UiScreen& screen) {
  const bool isForget = state == WifiSelectionState::FORGET_PROMPT;

  // Owned for the duration of the draw; the dialog wraps long SSIDs itself.
  const std::string ssidInfo = std::string(tr(STR_NETWORK_PREFIX)) + selectedSSID;

  const int selection = isForget ? forgetPromptSelection : savePromptSelection;
  fui::DialogOption options[2];
  options[0].label = isForget ? tr(STR_CANCEL) : tr(STR_YES);
  options[1].label = isForget ? tr(STR_FORGET_NETWORK) : tr(STR_NO);
  for (int i = 0; i < 2; i++) {
    options[i].action = ACTION_PROMPT;
    options[i].value = static_cast<int16_t>(i);
    options[i].state = selection == i ? fui::StateFocused : fui::StateNormal;
  }

  fui::OptionDialogProps props;
  props.title = isForget ? tr(STR_FORGET_NETWORK) : tr(STR_CONNECTED);
  props.headline = ssidInfo.c_str();
  props.message = isForget ? tr(STR_FORGET_AND_REMOVE) : tr(STR_SAVE_PASSWORD);
  props.options = options;
  props.optionCount = 2;
  // Stacked full-width options (matching OptionPopup): side-by-side halves
  // truncate the long "Forget network" label.
  props.verticalOptions = true;
  props.titleText = screen.theme().smallText;
  props.titleText.bold = true;
  // TextStyle defaults to maxLines=1 (ellipsis truncation); let the SSID
  // headline and the question wrap. optionDialogHeight measures with the same
  // styles, so the dialog grows to fit the wrapped lines.
  props.headlineText = screen.theme().bodyText;
  props.headlineText.maxLines = 2;
  props.messageText = screen.theme().smallText;
  props.messageText.maxLines = 3;
  props.buttonText = screen.theme().smallText;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  // defaultPopupStyles() (fui::optionDialog's fallback when styles is left
  // unset) has no border; opt one in explicitly using the theme's popup frame
  // metrics, matching OptionPopup::render().
  const auto& metrics = UITheme::getInstance().getMetrics();
  props.styles = fui::defaultPopupStyles();
  props.styles.normal.border = fui::Paint::solid(fui::Color::Black);
  props.styles.normal.borderWidth = static_cast<uint8_t>(metrics.popupFrameThickness);
  props.styles.normal.radius = static_cast<uint8_t>(metrics.popupCornerRadius);
  props.styles.selected = props.styles.normal;
  props.styles.focused = props.styles.normal;
  props.styles.active = props.styles.normal;
  props.styles.disabled = props.styles.normal;

  const fui::Rect body = screen.body();
  int16_t width = static_cast<int16_t>(renderer.getScreenWidth() * 3 / 4);
  if (width > body.width) width = body.width;
  const int16_t height = fui::optionDialogHeight(screen.target(), props, width);
  fui::optionDialog(screen.frame(), fui::centeredRect(body, fui::Size{width, height}), props);
}
