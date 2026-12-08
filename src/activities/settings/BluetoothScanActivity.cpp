#include "BluetoothScanActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace fui = freeink::ui;
namespace chrome = ui::chrome;

namespace {
constexpr int kHintGap = ui::pick(10, 12);
constexpr int kPillH = ui::pick(44, 56);
constexpr int kPillW = ui::pick(180, 240);

// "AABBCCDDEEFF" -> "AA:BB:CC:DD:EE:FF".
std::string prettyAddr(const char* addr) {
  std::string out;
  for (size_t i = 0; addr[i]; ++i) {
    if (i && i % 2 == 0) out += ':';
    out += addr[i];
  }
  return out;
}
}  // namespace

BluetoothScanActivity::BluetoothScanActivity(GfxRenderer& renderer, MappedInputManager& input)
    : UiListActivity("BluetoothScan", renderer, input) {}

void BluetoothScanActivity::onEnter() {
  count_ = 0;
  target_[0] = 0;
  bt::startScan();
  seenRevision_ = bt::revision();
  UiListActivity::onEnter();
  app.on(
      ACTION_RESCAN,
      [](const fui::ActionEvent&, void* ctx) {
        auto* self = static_cast<BluetoothScanActivity*>(ctx);
        self->target_[0] = 0;
        bt::startScan();
        self->refresh();
        self->requestUpdate();
      },
      this);
}

void BluetoothScanActivity::onExit() {
  bt::stopScan();
  // Nothing connected: hand the module back to the device speaker.
  if (!bt::headsetConnected() && bt::link() != bt::Link::Connecting) bt::disconnect();
  Activity::onExit();
}

void BluetoothScanActivity::refresh() {
  count_ = 0;
  for (int i = 0; i < bt::kMaxFound && bt::found(i, devices_[count_]); ++i) ++count_;
}

void BluetoothScanActivity::loop() {
  const uint32_t revision = bt::revision();
  if (revision != seenRevision_) {
    seenRevision_ = revision;
    refresh();
    if (target_[0]) {
      bt::Device current;
      bt::currentDevice(current);
      if (bt::headsetConnected() && !strcmp(current.addr, target_)) {
        // Remembered by the service; the settings page shows it connected.
        finish();
        return;
      }
      if (bt::link() == bt::Link::Idle) target_[0] = 0;  // failed (the service toasts)
    }
    requestUpdate();
  }
  UiListActivity::loop();
}

void BluetoothScanActivity::activateIndex(const int index) {
  if (index < 0 || index >= count_) return;
  nav.selected = index;
  snprintf(target_, sizeof(target_), "%s", devices_[index].addr);
  bt::connect(devices_[index]);
  requestUpdate();
}

void BluetoothScanActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  const int side = ui::pick(24, 30);
  const int w = renderer.getScreenWidth();

  // What to do, and how the search is going.
  const int line12 = renderer.getLineHeight(UI_12_FONT_ID);
  const int line10 = renderer.getLineHeight(UI_10_FONT_ID);
  const fui::Rect hint = screen.takeTop(static_cast<int16_t>(kHintGap + line12 + kHintGap / 2 + line10 + kHintGap),
                                        static_cast<int16_t>(kHintGap));
  renderer.drawText(UI_12_FONT_ID, side, hint.y + kHintGap, tr(STR_BT_SCAN_HINT), true, EpdFontFamily::BOLD);
  char status[64];
  const bool scanning = bt::scanning();
  if (scanning)
    snprintf(status, sizeof(status), "%s", tr(STR_BT_SCANNING));
  else if (count_)
    snprintf(status, sizeof(status), tr(STR_BT_SCAN_FOUND_FMT), count_);
  else
    snprintf(status, sizeof(status), "%s", tr(STR_BT_SCAN_EMPTY));
  renderer.drawText(UI_10_FONT_ID, side, hint.y + kHintGap + line12 + kHintGap / 2, status);
  chrome::rule(renderer, side, hint.y + hint.height - chrome::kHairline, w - side * 2);

  // 重新搜索 once the inquiry is over.
  if (!scanning) {
    const fui::Rect band = screen.takeBottom(static_cast<int16_t>(kPillH + kHintGap * 2), 0);
    const Rect pill{(w - kPillW) / 2, band.y + kHintGap, kPillW, kPillH};
    chrome::pill(renderer, pill, UI_12_FONT_ID, tr(STR_BT_SCAN_AGAIN), false);
    screen.frame().hit(fui::Rect{static_cast<int16_t>(pill.x), static_cast<int16_t>(pill.y),
                                 static_cast<int16_t>(pill.width), static_cast<int16_t>(pill.height)},
                       ACTION_RESCAN, 0, fui::InputTouch);
  }

  bt::Device current;
  bt::currentDevice(current);
  for (int i = 0; i < count_; ++i) {
    auto& item = items_[i];
    item = fui::ListItem{};
    item.label = devices_[i].name[0] ? devices_[i].name : tr(STR_BT_UNNAMED);
    item.actionValue = static_cast<int16_t>(i);
    if (!strcmp(current.addr, devices_[i].addr) && bt::link() == bt::Link::Connecting)
      subtitles_[i] = tr(STR_BT_STATE_CONNECTING);
    else if (!strcmp(current.addr, devices_[i].addr) && bt::headsetConnected())
      subtitles_[i] = tr(STR_BT_STATE_CONNECTED);
    else
      subtitles_[i] = prettyAddr(devices_[i].addr);
    item.subtitle = subtitles_[i].c_str();
  }

  fui::ListProps props;
  props.items = items_;
  props.count = static_cast<uint16_t>(count_);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.labelText = screen.theme().titleText;
  props.labelText.maxLines = 1;
  props.labelText.bold = true;
  props.rowHeight = ui::pick(80, 100);
  props.rowPaddingY = ui::pick(8, 10);
  props.rowGap = 0;
  props.rowInset = side;
  props.sidePadding = ui::pick(4, 6);
  props.rowRadius = 0;
  props.rowStyles = fui::selectedPlainListRowStyles();
  props.separatorPaint = fui::Paint::solid(fui::Color::Black);
  props.subtitleText = screen.theme().bodyText;
  props.subtitleText.maxLines = 1;
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  if (count_) screen.list(props);
}

const char* BluetoothScanActivity::headerTitle() const { return tr(STR_BT_ADD_HEADSET); }
