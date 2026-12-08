#include "FrontlightPanelActivity.h"
#include "apps/WeReadInstall.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalFrontlight.h>
#include <bobo/input.h>
#include <I18n.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "ControlCenterPreview.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "activities/RenderLock.h"
#include "activities/reader/WeReadStreamer.h"
#include "activities/settings/BluetoothScanActivity.h"
#include "activities/settings/BluetoothSettingsActivity.h"
#include "activities/settings/SettingsActivity.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadReadingSync.h"
#include "activities/weread/WeReadSyncStatusActivity.h"
#include "ai/VoiceAudio.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "audio/BluetoothAudio.h"
#include "components/DisplayAnim.h"
#include "components/Frost.h"
#include "components/UiAppHelpers.h"
#if BOBO_BUTTON_UI
#include "components/UITheme.h"
#endif
#include "network/Cellular.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_SLIDER = 1;  // value = slider index in the layout
constexpr fui::ActionId ACTION_SLIDER_ICON = 3;  // value = slider index: its icon disc (lamp on/off, mute)
constexpr fui::ActionId ACTION_TILE = 6;    // value = runTile() index
constexpr fui::ActionId ACTION_WIFI_OFFLINE = 7;
constexpr fui::ActionId ACTION_WIFI_ONLINE = 8;
constexpr fui::ActionId ACTION_CLOSE = 9;
constexpr fui::ActionId ACTION_RECORDS = 10;
constexpr fui::ActionId ACTION_HEADSET = 12;
constexpr fui::ActionId ACTION_CELL_ON = 13;
constexpr fui::ActionId ACTION_SETTINGS = 14;
constexpr fui::ActionId ACTION_NP_OPEN = 15;
constexpr fui::ActionId ACTION_NP = 16;  // value = nowplaying::Command

// runTile() indices (the round keys).
constexpr int TILE_NIGHT = 0;
constexpr int TILE_REFRESH = 1;
constexpr int TILE_ROTATE = 2;
constexpr int TILE_TOUCH = 3;
constexpr int TILE_SAVER = 4;

// Mute (the volume icon) is the output's volume at 0, which every player already honours; the level it took
// away comes back on the next tap (this boot only; after a restart, or when none is known, kUnmuteLevel).
uint8_t g_unmuteLevel = 0;
constexpr uint8_t kUnmuteLevel = 50;

// Side volume keys on the panel: five percent per press, repeating while held.
constexpr int VOLUME_STEP = 5;
// One percent per press on the physical Left/Right keys (they repeat while
// held), so a level can still be set exactly.
constexpr int BRIGHTNESS_STEP = 1;
// The dimmest setting is 1%, not 0: turning the light off is what the lamp
// key is for, so a 0% "on" level would only be a second, worse way to reach
// the same place.
constexpr uint8_t MIN_BRIGHTNESS = 1;
// The card's clock moves this often while it plays (a repaint of the card's pixels only).
constexpr unsigned long NP_TICK_MS = 5000;
// Room left above the grabber before the empty part of the sheet closes it.
constexpr int kCloseGap = ui::pick(12, 16);

fui::Rect hitRect(const Rect& r) {
  return fui::Rect{static_cast<int16_t>(r.x), static_cast<int16_t>(r.y), static_cast<int16_t>(r.width),
                   static_cast<int16_t>(r.height)};
}

// The 4G state when 4G carries the network: what keeps the link from working, or "已连接".
const char* cellState() {
  const auto status = cellular::status();
  if (status.probing) return tr(STR_CELL_REGISTERING);
  switch (status.state) {
    case cellular::State::Starting:
    case cellular::State::Registering:
      return tr(STR_CELL_REGISTERING);
    case cellular::State::NoSim:
      return tr(STR_CELL_NO_SIM);
    case cellular::State::NoService:
    case cellular::State::Failed:
      return tr(STR_CELL_NO_SERVICE);
    case cellular::State::NoModule:
      return tr(STR_CELL_NO_MODULE);
    case cellular::State::Online:
      return tr(STR_CC_LINK_ON);
    default:
      return tr(STR_CC_LINK_NONE);
  }
}

// The n-th (0-based) entry of a comma-separated list string, into out.
void listEntry(const char* list, int n, char* out, const size_t size) {
  const char* p = list;
  for (; n > 0 && p; --n)
    if ((p = strchr(p, ','))) ++p;
  if (!p) {
    out[0] = 0;
    return;
  }
  const char* end = strchr(p, ',');
  snprintf(out, size, "%.*s", static_cast<int>(end ? end - p : strlen(p)), p);
}

// The header's date, from STR_CC_DATE_FMT ({m} month, {d} day, {w} weekday, {n} month name):
// "11月21日 周五" / "Fri, Nov 21". Empty without a clock.
void formatDate(char* out, const size_t size) {
  out[0] = 0;
  std::tm t{};
  if (!halClock.isAvailable() || !halClock.localTime(t)) return;
  char weekday[16], month[16];
  listEntry(tr(STR_CC_WEEKDAYS), (t.tm_wday + 6) % 7, weekday, sizeof(weekday));
  listEntry(tr(STR_ME_MONTHS), t.tm_mon, month, sizeof(month));
  size_t len = 0;
  for (const char* p = tr(STR_CC_DATE_FMT); *p && len + 1 < size;) {
    char token[16] = {};
    if (p[0] == '{' && p[1] && p[2] == '}') {
      switch (p[1]) {
        case 'm':
          snprintf(token, sizeof(token), "%d", t.tm_mon + 1);
          break;
        case 'd':
          snprintf(token, sizeof(token), "%d", t.tm_mday);
          break;
        case 'w':
          snprintf(token, sizeof(token), "%s", weekday);
          break;
        case 'n':
          snprintf(token, sizeof(token), "%s", month);
          break;
        default:
          break;
      }
      len += snprintf(out + len, size - len, "%s", token);
      len = std::min(len, size - 1);
      p += 3;
    } else {
      out[len++] = *p++;
      out[len] = 0;
    }
  }
}
}  // namespace

FrontlightPanelActivity::FrontlightPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("FrontlightPanel", renderer, mappedInput), UiAppHost(renderer) {}

void FrontlightPanelActivity::onEnter() {
  Activity::onEnter();

  // A stored 0% predates the 1% floor (or came from the web settings): show it
  // as the floor rather than a level the slider can no longer produce. onExit
  // persists that, which is the intent — 0 is not a brightness any more.
  brightness = std::max(MIN_BRIGHTNESS, Frontlight.brightness());
  warmth = Frontlight.warmth();
  lightOn = Frontlight.isOn();
  lightOnChanged = false;
  // The slider sets the volume of the output in use (speaker or headset).
  volume = voice::outputVolume();
  speakerVolumeAtEnter = SETTINGS.speakerVolume;
  headsetVolumeAtEnter = SETTINGS.headsetVolume;
  contactHeld = false;
  sliderChanged = false;
  keyCount = 0;
  panelBottom = 0;
  backdropPending_ = true;
  baked_ = false;
  animateOpen_ = true;
  closing_ = false;
#if BOBO_BUTTON_UI
  focus_ = 0;
  adjusting_ = false;
  adjustValue_ = 0;
#endif
  npRevision_ = nowplaying::revision() + ccpreview::revision();
  nowplaying::snapshot(np_);
  npTickAt_ = bobo::time::millis();

  // Seed the touch key's restore mode from the live setting, so toggling off
  // and back on within this session returns to the mode the user had.
  if (SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF) {
    touchModeRestore = SETTINGS.touchReaderControls;
  }

  resetUi();
  app.on(ACTION_SLIDER, &FrontlightPanelActivity::onSliderEvent, this);
  app.on(ACTION_SLIDER_ICON, &FrontlightPanelActivity::onSliderIconEvent, this);
  app.on(ACTION_TILE, &FrontlightPanelActivity::onTileEvent, this);
  app.on(ACTION_WIFI_OFFLINE, &FrontlightPanelActivity::onWifiOfflineEvent, this);
  app.on(
      ACTION_CLOSE, [](const fui::ActionEvent&, void* ctx) { static_cast<FrontlightPanelActivity*>(ctx)->close(); },
      this);
  app.on(ACTION_WIFI_ONLINE, &FrontlightPanelActivity::onWifiOnlineEvent, this);
  app.on(ACTION_CELL_ON, &FrontlightPanelActivity::onCellOnEvent, this);
  app.on(
      ACTION_HEADSET,
      [](const fui::ActionEvent&, void* ctx) { static_cast<FrontlightPanelActivity*>(ctx)->runHeadsetKey(); }, this);
  app.on(
      ACTION_SETTINGS,
      [](const fui::ActionEvent&, void*) { activityManager.goToSettings(static_cast<int>(SettingPage::Root)); },
      this);
  app.on(
      ACTION_NP_OPEN,
      [](const fui::ActionEvent&, void* ctx) { static_cast<FrontlightPanelActivity*>(ctx)->openNowPlayingApp(); },
      this);
  app.on(ACTION_NP, &FrontlightPanelActivity::onNowPlayingEvent, this);
  btRevision = bt::revision();
  app.on(
      ACTION_RECORDS,
      [](const fui::ActionEvent&, void* ctx) {
        auto* self = static_cast<FrontlightPanelActivity*>(ctx);
        if (!weread::installed()) return;
        auto page = makeUniqueNoThrow<WeReadSyncStatusActivity>(self->renderer, self->mappedInput);
        if (page)
          self->startActivityForResult(std::move(page), [self](const ActivityResult&) { self->requestUpdate(); });
      },
      this);
  app.setScreen(&FrontlightPanelActivity::panelScreen, this);
  requestUpdate();
}

void FrontlightPanelActivity::onWifiOfflineEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_OFFLINE) {
    SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_OFFLINE;
    if (weread::installed()) {
      WeReadBackground::instance().cancelNetwork();
      WeReadStreamer::stop(true);
    }
    SETTINGS.saveToFile();
    bobo::net::shutdown(self->renderer);
    self->requestUpdate();
  }
}

void FrontlightPanelActivity::onWifiOnlineEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
    SETTINGS.netTransport = 0;  // 关闭 -> Wi-Fi
    SETTINGS.saveToFile();
    bobo::net::request();
    if (weread::installed()) WeReadStreamer::resumeDownload();
    self->requestUpdate();
  }
}

// Wi-Fi -> 4G (boards with the module): Wi-Fi goes down and the link starts at once, since
// registering takes a while. While the probe has no answer yet, it runs first.
void FrontlightPanelActivity::onCellOnEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  SETTINGS.netTransport = 1;
  SETTINGS.saveToFile();
  if (!cellular::known()) cellular::probe();
  bobo::net::shutdown(self->renderer);
  bobo::net::request();
  self->requestUpdate();
}

void FrontlightPanelActivity::persistLightSettings() {
  // brightness/warmth are always restored unconditionally on boot (see
  // main.cpp), so they never diverge from SETTINGS at onEnter() — comparing
  // against SETTINGS here only fires on a genuine user change. lightOn has
  // no such guarantee (see lightOnChanged's declaration), so it's gated on
  // the user actually having touched it this session instead.
  // The volumes are applied to SETTINGS live (voice::setSpeakerVolume); they
  // only need saving when the user moved one this session.
  const bool changed = SETTINGS.frontlightBrightness != brightness || SETTINGS.frontlightWarmth != warmth ||
                       (lightOnChanged && SETTINGS.frontlightOn != (lightOn ? 1 : 0)) ||
                       SETTINGS.speakerVolume != speakerVolumeAtEnter || SETTINGS.headsetVolume != headsetVolumeAtEnter;
  if (changed) {
    SETTINGS.frontlightBrightness = brightness;
    SETTINGS.frontlightWarmth = warmth;
    if (lightOnChanged) SETTINGS.frontlightOn = lightOn ? 1 : 0;
    SETTINGS.saveToFile();
  }
}

void FrontlightPanelActivity::onExit() {
  persistLightSettings();
  openedOver_.reset();
  frostedPage_.reset();
  sheet_.reset();
  Activity::onExit();
}

void FrontlightPanelActivity::onSliderEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  // Drag or tap: the SDK's permille across the touch rect, mapped onto the drawn track (dead band at
  // each end, so 0 and 100 are reachable).
  if (event.dragPermille < 0) return;
  const int index = event.value;
  const ui::cc::Layout& l = self->layout_;
  if (index < 0 || index >= l.sliderCount || index >= self->model_.sliderCount) return;
  const Rect& touch = l.sliderTouch[index];
  const int x = touch.x + event.dragPermille * std::max(0, touch.width - 1) / 1000;
  self->setSlider(self->model_.sliders[index], ui::cc::sliderLevel(l, index, x));
}

void FrontlightPanelActivity::setSlider(const ui::cc::Slider slider, const uint8_t level) {
  switch (slider) {
    case ui::cc::Slider::Brightness: {
      const uint8_t next = std::max(MIN_BRIGHTNESS, level);
      if (next != brightness) {
        brightness = next;
        Frontlight.setBrightness(next);
        sliderChanged = true;
      }
      if (!lightOn) {
        lightOn = true;
        lightOnChanged = true;
        Frontlight.setOn(true);
        sliderChanged = true;
      }
      break;
    }
    case ui::cc::Slider::Warmth:
      if (level == warmth) return;
      warmth = level;
      Frontlight.setWarmth(level);
      sliderChanged = true;
      break;
    case ui::cc::Slider::Volume:
      if (level == volume) return;
      volume = level;
      voice::setSpeakerVolume(level);
      sliderChanged = true;
      break;
  }
}

void FrontlightPanelActivity::adjustVolume(const int delta) {
  const int next = std::max(0, std::min(100, static_cast<int>(volume) + delta));
  if (next == volume) return;
  volume = static_cast<uint8_t>(next);
  voice::setSpeakerVolume(volume);
  requestUpdate();
}

void FrontlightPanelActivity::onSliderIconEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  const int index = event.value;
  if (index < 0 || index >= self->model_.sliderCount) return;
  if (self->model_.sliders[index] == ui::cc::Slider::Volume)
    self->toggleMute();
  else
    self->toggleLight();  // the brightness and the warmth icon: the lamp
}

void FrontlightPanelActivity::onTileEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->runTile(event.value);
}

void FrontlightPanelActivity::onNowPlayingEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (nowplaying::control(static_cast<nowplaying::Command>(event.value))) {
    self->refreshNowPlaying();
    self->requestUpdate();
  }
}

void FrontlightPanelActivity::runTile(const int idx) {
  switch (idx) {
    case TILE_NIGHT:  // Night mode (inverted output polarity, applied to the whole UI)
      SETTINGS.screenInverted = SETTINGS.screenInverted ? 0 : 1;
      SETTINGS.saveToFile();
      // Inversion rewrites every pixel; take the clean waveform so the panel
      // does not keep a ghost of the old polarity.
      cleanRefreshPending = true;
      requestUpdate();
      break;
    case TILE_REFRESH:  // Ghost-cleanup refresh of the whole frame
      // Refreshing with the panel still up would clean a frame the user is
      // about to dismiss anyway: drop the panel first and let the repaint of
      // the screen underneath carry the clean waveform instead.
      renderer.promoteNextRefresh(HalDisplay::FULL_REFRESH);
      close();
      break;
    case TILE_ROTATE:  // Cycle the reading orientation
      SETTINGS.orientation = (SETTINGS.orientation % 2) ? 0 : 1;
      SETTINGS.saveToFile();
      // Only the setting changes: turning the renderer cropped the portrait-only
      // screens the panel opens over. The reader reflows on its next loop().
      requestUpdate();
      break;
    case TILE_TOUCH:  // Touch reader controls (for reading with the palm on the glass)
      // Toggles the existing Settings -> Controls option, nothing lower-level:
      // that setting only governs the reader's tap/swipe handling, so the
      // panel's own gestures (including the swipe that reopens it) keep
      // working while it is off. Off remembers the mode (Tap/Swipe/Inverted
      // Tap) so toggling back does not stomp the user's choice.
      if (SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF) {
        touchModeRestore = SETTINGS.touchReaderControls;
        SETTINGS.touchReaderControls = CrossPointSettings::TOUCH_READER_OFF;
      } else {
        SETTINGS.touchReaderControls = touchModeRestore;
      }
      SETTINGS.saveToFile();
      requestUpdate();
      break;
    case TILE_SAVER:  // 超省电模式 (设置 › 显示与锁屏 › 电源); powersaver::tick() applies it on the main loop
      SETTINGS.powerSaver = SETTINGS.powerSaver ? 0 : 1;
      SETTINGS.saveToFile();
      requestUpdate();
      break;
    default:
      break;
  }
}

void FrontlightPanelActivity::runHeadsetKey() {
  if (bt::link() == bt::Link::Connected || bt::link() == bt::Link::Connecting) {
    bt::disconnect();
  } else if (!bt::connectLast()) {
    // No headset yet: 添加耳机, back to the panel after.
    auto scan = makeUniqueNoThrow<BluetoothScanActivity>(renderer, mappedInput);
    if (scan) startActivityForResult(std::move(scan), [this](const ActivityResult&) { requestUpdate(); });
    return;
  }
  requestUpdate();
}

void FrontlightPanelActivity::openBluetoothSettings() {
  // Like goToSettings(): the page replaces the stack (it is not a table page).
  auto page = makeUniqueNoThrow<BluetoothSettingsActivity>(renderer, mappedInput);
  if (page) activityManager.replaceActivity(std::move(page));
}

void FrontlightPanelActivity::openNowPlayingApp() {
  // The app the session belongs to; like a long-press page it replaces the stack. Without one (or not
  // installed) the tap does nothing.
  if (!np_.ownerApp[0]) return;
  const apps::AppInfo* app = apps::registry().find(np_.ownerApp);
  if (!app) return;
  auto screen = apps::makeAppActivity(*app, renderer, mappedInput);
  if (screen) activityManager.replaceActivity(std::move(screen));
}

void FrontlightPanelActivity::refreshNowPlaying() {
  RenderLock lock;
  nowplaying::snapshot(np_);
  npTickAt_ = bobo::time::millis();
}

void FrontlightPanelActivity::adjustBrightness(const int delta) {
  int next = static_cast<int>(brightness) + delta;
  if (next < MIN_BRIGHTNESS) next = MIN_BRIGHTNESS;
  if (next > 100) next = 100;
  if (next == brightness) return;
  brightness = static_cast<uint8_t>(next);
  Frontlight.setBrightness(brightness);
  if (!lightOn) {
    lightOn = true;
    lightOnChanged = true;
    Frontlight.setOn(true);
  }
  requestUpdate();
}

void FrontlightPanelActivity::toggleLight() {
  lightOn = !lightOn;
  lightOnChanged = true;
  Frontlight.setOn(lightOn);
  requestUpdate();
}

void FrontlightPanelActivity::toggleMute() {
  // A drag on the slider while muted just sets a level (that unmutes too). onExit saves the volume.
  if (volume > 0) {
    g_unmuteLevel = volume;
    volume = 0;
  } else {
    volume = g_unmuteLevel ? g_unmuteLevel : kUnmuteLevel;
    g_unmuteLevel = 0;
  }
  voice::setSpeakerVolume(volume);
  requestUpdate();
}

void FrontlightPanelActivity::close() {
  // 系统动画: the sheet slides back up and the page comes back under it (needs the page: openedOver_).
  if (!closing_ && openedOver_ && sheetSlides()) {
    closing_ = true;
    RenderLock lock;
    slideSheet(openedOver_.get(), /*opening=*/false);
  }
  finish();
}

bool FrontlightPanelActivity::sheetSlides() const {
  return displayanim::available() && renderer.getOrientation() == GfxRenderer::Orientation::Portrait &&
         renderer.getScreenWidth() < renderer.getScreenHeight();
}

// The sheet as the frame holds it now (with what lies below it) slides between the top edge and its place over
// `page`, as fast black/white animation (components/DisplayAnim.h); the normal refresh that follows brings the greys
// and the frost. Afterwards the frame holds the sheet (opening) or the page (closing). Caller holds the RenderLock.
void FrontlightPanelActivity::slideSheet(const uint8_t* page, const bool opening) {
  uint8_t* frame = renderer.getFrameBuffer();
  const size_t bytes = renderer.getBufferSize();
  const int rows = HalDisplay::DISPLAY_HEIGHT, stride = HalDisplay::DISPLAY_WIDTH_BYTES;
  const int bottom = std::min<int>(panelBottom, HalDisplay::DISPLAY_WIDTH);
  if (!page || !frame || bottom <= 0 || bytes < static_cast<size_t>(rows) * stride) return;
  HalMemory::PsramBuffer sheet = HalMemory::allocatePsram(bytes);
  if (!sheet) return;
  memcpy(sheet.get(), frame, bytes);
  memcpy(frame, opening ? page : sheet.get(), bytes);  // what the glass shows now
  if (!displayanim::begin(renderer)) {
    memcpy(frame, opening ? sheet.get() : page, bytes);
    return;
  }
  constexpr int kSteps = 8;
  unsigned long due = bobo::time::millis();
  for (int k = 1; k <= kSteps; ++k) {
    const int t = displayanim::easeOut(k, kSteps);
    int visible = bottom * (opening ? t : 1000 - t) / 1000;
    visible = bottom - (bottom - visible + 7) / 8 * 8;  // the sheet's first row on a byte
    if (k == kSteps) visible = opening ? bottom : 0;
    if (visible < 0) visible = 0;
    displayanim::composeTopSheet(frame, sheet.get(), page, bottom, visible, rows, stride);
    displayanim::present(renderer);
    due += displayanim::kFrameMs;
    const unsigned long now = bobo::time::millis();
    if (k < kSteps && due > now) bobo::time::delay(due - now);
  }
  displayanim::end();
  memcpy(frame, opening ? sheet.get() : page, bytes);
}

bool FrontlightPanelActivity::handleHomeGesture() {
  close();
  return true;
}

int FrontlightPanelActivity::keyAt(const int x, const int y) const {
  const int count = std::min<int>(keyCount, kMaxKeys);
  for (int i = 0; i < count; ++i) {
    const auto& r = keyCells[i].cell;
    if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) return i;
  }
  return -1;
}

bool FrontlightPanelActivity::capturesScreenLongPress() const {
  // Taken while the screen is busy (ActivityManager queues it): a hold on a
  // key only, never one resting on a slider.
  int x = 0, y = 0;
  return mappedInput.isScreenTouchHeld(x, y) && keyAt(x, y) >= 0;
}

bool FrontlightPanelActivity::handleKeyLongPress() {
  if (!routingReady()) return false;
  // Consuming a long-press suppresses the rest of the contact, so a live one
  // is only read while the finger is on a key. A replayed or serial LONG_TAP
  // has no live contact and is read as is.
  int x = 0, y = 0;
  if (mappedInput.isScreenTouchHeld(x, y) && keyAt(x, y) < 0) return false;
  if (!mappedInput.wasScreenLongPress(x, y)) return false;
  const int key = keyAt(x, y);
  if (key < 0 || keyCells[key].page == 0) return false;
  haptic_feedback::touchAction(true);
  if (keyCells[key].page == static_cast<uint8_t>(SettingPage::Bluetooth)) {
    openBluetoothSettings();
    return true;
  }
  // goToSettings replaces the whole stack: this sheet exits like any other
  // way out (onExit persists the light levels), the screen under it closes.
  activityManager.goToSettings(keyCells[key].page);
  return true;
}

void FrontlightPanelActivity::loop() {
  if (bobo::time::millis() - taskCheckedAt_ >= 5000) {
    taskCheckedAt_ = bobo::time::millis();
    // What the Wi-Fi tile and the notice show: the link, the 4G state, the WeRead sync state.
    char next[96];
    const auto cell = cellular::status();
    const bool installed = weread::installed();
    snprintf(next, sizeof(next), "%u/%u/%u/%u", unsigned(bobo::net::wifi::status()),
             installed ? unsigned(WeReadReadingSync::status()) : 0U, installed ? WeReadReadingSync::pendingPositions() : 0U, unsigned(cell.state) * 10 + cell.bars + (cell.probing ? 100U : 0U));
    if (strcmp(next, taskSnapshot_)) {
      snprintf(taskSnapshot_, sizeof(taskSnapshot_), "%s", next);
      requestUpdate();
    }
  }

#if BOBO_BUTTON_UI
  pageLoop();
  return;
#endif

  if (const uint32_t revision = bt::revision(); revision != btRevision) {
    // The headset tile and the volume slider follow the output in use.
    btRevision = revision;
    volume = voice::outputVolume();
    requestUpdate();
  }

  // The now-playing card: at once on a change of item, state or route; every few seconds for the
  // position while it plays (only the card's pixels change, so the fast refresh stays local to it).
  if (const uint32_t revision = nowplaying::revision() + ccpreview::revision(); revision != npRevision_) {
    npRevision_ = revision;
    refreshNowPlaying();
    requestUpdate();
  } else if (np_.state == nowplaying::State::Playing && bobo::time::millis() - npTickAt_ >= NP_TICK_MS) {
    refreshNowPlaying();
    requestUpdate();
  }

  if (handleKeyLongPress()) return;

  // Routing is done by hand (not routeTouch) to close a contact whose release
  // edge never arrived (below).
  fui::InputSnapshot snap{};
  fui::ActionEvent event{};
  bool routed = false;
  if (routingReady()) {
    snap = touchSnapshotFrom(mappedInput);
    // A live pass with no hold and no release after a held one means the
    // contact's release edge never reached routing (consumed elsewhere, or
    // the deferred-input queue overflowed). Close it off-target here: an
    // unreleased contact keeps the SDK's drag binding alive, and the next
    // touch anywhere on the panel would then drive the last slider.
    // Replay passes never report a hold, so they cannot be judged this way.
    if (contactHeld && !snap.touchHeld && !snap.touchReleased && !MappedInputManager::replaying()) {
      fui::InputSnapshot lift{};
      lift.touchReleased = true;
      lift.touchX = -1;
      lift.touchY = -1;
      route(lift);
      contactHeld = false;
      if (sliderChanged) requestUpdate();
      sliderChanged = false;
    }
    if (snap.touchPressed || snap.touchReleased || snap.touchHeld) {
      routed = true;
      event = route(snap);
      contactHeld = snap.touchHeld && !snap.touchReleased;
    }
  }

  if (routed) {
    const bool sliderEvent = event.action == ACTION_SLIDER;
    // A finger resting on a slider dispatches every frame; only repaint when
    // the level moved, so the panel is not refreshed for nothing.
    if (app.invalidated() && (!sliderEvent || sliderChanged)) requestUpdate();
    sliderChanged = false;
    if (event) {
      if (sliderEvent) draggingSlider = true;
      return;
    }
    // Swipe up dismisses the sheet, the way it was pulled down from the top
    // edge. draggingSlider keeps a fast slider flick from closing it.
    if (!draggingSlider && mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Up) {
      close();
      return;
    }
  }
  if (draggingSlider) {
    if (!snap.touchHeld) draggingSlider = false;
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    close();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    toggleLight();
    return;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left},
                                       [this] { adjustBrightness(-BRIGHTNESS_STEP); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right},
                                       [this] { adjustBrightness(BRIGHTNESS_STEP); });
  // The side keys are the volume rocker (vol+ = Up, vol- = Down).
  if (voice::VoiceAudio::supported()) {
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [this] { adjustVolume(VOLUME_STEP); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [this] { adjustVolume(-VOLUME_STEP); });
  }
}

void FrontlightPanelActivity::buildModel() {
  ui::cc::Model m;
  m.raised = SETTINGS.controlCenter3d != 0;  // first: the notice below may return early
  formatDate(date_, sizeof(date_));
  m.date = date_[0] ? date_ : tr(STR_CC_TITLE);

  // Wi-Fi tile: Wi-Fi -> 4G -> 关闭 -> Wi-Fi on boards with the 4G module (an unknown module counts
  // until the probe answers), Wi-Fi <-> 关闭 elsewhere.
  const bool online = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE;
  const bool cellPossible = cellular::present() || !cellular::known();
  if (online && cellular::selected()) {
    m.wifi = ui::cc::Tile{true, ui::cc::TileGlyph::Cellular, tr(STR_CELL_KEY), cellState()};
  } else if (!online) {
    m.wifi = ui::cc::Tile{false, ui::cc::TileGlyph::WifiOff, tr(STR_CC_WIFI_NAME), tr(STR_CC_LINK_OFF)};
  } else if (SETTINGS.netTransport == 1 && !cellPossible) {
    // 4G was picked but the probe found no module: the Wi-Fi tile says so.
    m.wifi = ui::cc::Tile{true, ui::cc::TileGlyph::Wifi, tr(STR_CC_WIFI_NAME), tr(STR_CELL_NO_MODULE)};
  } else if (bobo::net::wifi::connected()) {
    snprintf(wifiName_, sizeof(wifiName_), "%s", bobo::net::wifi::ssid().c_str());
    m.wifi = ui::cc::Tile{true, ui::cc::TileGlyph::Wifi, wifiName_[0] ? wifiName_ : tr(STR_CC_WIFI_NAME),
                          tr(STR_CC_LINK_ON)};
  } else {
    m.wifi = ui::cc::Tile{true, ui::cc::TileGlyph::Wifi, tr(STR_CC_WIFI_NAME), tr(STR_CC_LINK_NONE)};
  }
  m.cellGlyph = &cellular::drawGlyph;
  m.cellGlyphW = cellular::kGlyphW;
  m.cellGlyphH = cellular::kGlyphH;

  // Headset tile: connected (name), connecting, or not connected.
  m.headsetTile = bt::supported();
  const char* devName = ccpreview::headset();  // development builds: a stand-in, display only
  const bool connected = devName || bt::headsetConnected();
  const bool connecting = !connected && bt::link() == bt::Link::Connecting;
  const char* headsetName = devName ? devName : bt::headsetName();
  if (connected) {
    m.headset = ui::cc::Tile{true, ui::cc::TileGlyph::Headset, headsetName[0] ? headsetName : tr(STR_CC_HEADSET),
                             tr(STR_CC_LINK_ON)};
  } else {
    m.headset = ui::cc::Tile{false, ui::cc::TileGlyph::Headset, tr(STR_CC_HEADSET),
                             connecting ? tr(STR_BT_STATE_CONNECTING) : tr(STR_CC_LINK_NONE)};
  }

  // Round keys: 超省电模式 first (the lamp is switched from the brightness slider's icon), night, touch,
  // landscape and the refresh action.
  const auto addKey = [&m](const ui::cc::Key key, const bool on) {
    m.keys[m.keyCount] = key;
    m.keyOn[m.keyCount] = on;
    ++m.keyCount;
  };
  const bool lamp = Frontlight.present();
  addKey(ui::cc::Key::Saver, SETTINGS.powerSaver != 0);
  addKey(ui::cc::Key::Night, SETTINGS.screenInverted != 0);
  if (mappedInput.hasTouch()) {
    addKey(ui::cc::Key::Touch, SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF);
  }
  addKey(ui::cc::Key::Rotate, SETTINGS.orientation % 2 != 0);
  addKey(ui::cc::Key::Refresh, false);

  // Sliders: brightness and warmth need the lamp, volume needs audio output.
  // The icon disc shows the state its tap switches: the lamp (both light sliders), the sound (0 = muted).
  const auto addSlider = [&m](const ui::cc::Slider slider, const uint8_t level, const bool on) {
    m.sliders[m.sliderCount] = slider;
    m.levels[m.sliderCount] = level;
    m.sliderOn[m.sliderCount] = on;
    ++m.sliderCount;
  };
  if (lamp) {
    addSlider(ui::cc::Slider::Brightness, brightness, lightOn);
    if (Frontlight.hasColorTemperature()) addSlider(ui::cc::Slider::Warmth, warmth, lightOn);
  }
  if (voice::VoiceAudio::supported()) addSlider(ui::cc::Slider::Volume, volume, volume > 0);
  m.volumeOnHeadset = connected || connecting;

  // The now-playing card.
  if (np_.state != nowplaying::State::None) {
    m.np = &np_;
    m.sourceLabel = np_.source == nowplaying::Source::Radio     ? tr(STR_CC_SRC_RADIO)
                    : np_.source == nowplaying::Source::Podcast ? tr(STR_CC_SRC_PODCAST)
                                                                : tr(STR_CC_SRC_MUSIC);
    m.outputName = np_.route == nowplaying::Route::Headset ? (headsetName[0] ? headsetName : tr(STR_CC_HEADSET))
                                                           : tr(STR_BT_OUT_SPEAKER);
  }

  // The notice: only while the WeRead progress needs something (the old second task row).
  if (!weread::installed()) {
    m.notice = nullptr;
    model_ = m;
    return;
  }
  uint32_t pending = WeReadReadingSync::pendingPositions();
  const auto state = WeReadReadingSync::status();
  bool failed = pending && state == WeReadReadingSync::Status::NetworkError;
  bool login = pending && state == WeReadReadingSync::Status::LoginRequired;
  // Development builds: a stand-in state (display only).
  uint32_t devPending = 0;
  switch (ccpreview::notice(devPending)) {
    case ccpreview::Notice::Login:
      pending = 1, login = true, failed = false;
      break;
    case ccpreview::Notice::Failed:
      pending = 1, failed = true, login = false;
      break;
    case ccpreview::Notice::Pending:
      pending = devPending, failed = login = false;
      break;
    default:
      break;
  }
  notice_[0] = 0;
  if (failed)
    snprintf(notice_, sizeof(notice_), "%s", tr(STR_CC_NOTICE_FAILED));
  else if (login)
    snprintf(notice_, sizeof(notice_), "%s", tr(STR_CC_NOTICE_LOGIN));
  else if (pending)
    snprintf(notice_, sizeof(notice_), tr(STR_CC_NOTICE_PENDING), static_cast<unsigned>(pending));
  m.notice = notice_[0] ? notice_ : nullptr;
  model_ = m;
}

int FrontlightPanelActivity::computePanelBottom(const ui::cc::Layout& layout) const {
  // Portrait: a sheet from the top edge as tall as its content; the page stays visible below it. Its
  // edge goes down to the next blank run of rows of that page (at most kSnapRange px), so it never
  // cuts through a line of text. Landscape has no room for the sheet beside the page, so the sheet
  // takes the whole height.
  const int h = renderer.getScreenHeight();
  if (layout.width > h) return h;
  const int nominal = std::min(h, layout.contentBottom);
  if (nominal <= panelBottom) return panelBottom;  // only grows while open
  const int lastStart = std::min(h - ui::cc::kSnapRows, nominal + ui::cc::kSnapRange);
  int run = 0;
  for (int y = nominal; y < lastStart + ui::cc::kSnapRows - 1; ++y) {
    run = renderer.logicalRowBlank(y) ? run + 1 : 0;
    if (run == ui::cc::kSnapRows) {
      const int start = y - ui::cc::kSnapRows + 1;
      if (start < lastStart) return std::min(h, start + ui::cc::kSnapOffset);
      break;
    }
  }
  return nominal;
}

void FrontlightPanelActivity::panelScreen(UiScreen& screen, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->buildPanelScreen(screen);
}

void FrontlightPanelActivity::buildPanelScreen(UiScreen& screen) {
  const ui::cc::Layout& l = layout_;
  const ui::cc::Model& m = model_;
  ui::cc::draw(renderer, m, l, panelBottom);

  // Touch: registered in drawing order, so a control inside the card wins over the card (the SDK
  // looks from the last). Long-press cells: tiles, round keys, the output chip.
  int cells = 0;
  const auto cell = [&](const Rect& rect, const SettingPage page) {
    if (cells < kMaxKeys) keyCells[cells++] = KeyCell{rect, static_cast<uint8_t>(page)};
  };
  screen.frame().hit(hitRect(l.settings), ACTION_SETTINGS, 0, fui::InputTouch);

  const bool online = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE;
  const bool cellPossible = cellular::present() || !cellular::known();
  const fui::ActionId wifiAction = !online                           ? ACTION_WIFI_ONLINE
                                   : cellular::selected() || !cellPossible ? ACTION_WIFI_OFFLINE
                                                                          : ACTION_CELL_ON;
  screen.frame().hit(hitRect(l.tiles[0]), wifiAction, 0, fui::InputTouch);
  cell(l.tiles[0], SettingPage::Network);
  if (m.headsetTile) {
    screen.frame().hit(hitRect(l.tiles[1]), ACTION_HEADSET, 0, fui::InputTouch);
    cell(l.tiles[1], SettingPage::Bluetooth);
  }

  for (int i = 0; i < l.keyCount; ++i) {
    fui::ActionId action = ACTION_TILE;
    int16_t value = 0;
    SettingPage page = SettingPage::Display;
    switch (m.keys[i]) {
      case ui::cc::Key::Saver:
        value = TILE_SAVER;  // long-press: 显示与锁屏, the page its setting is on
        break;
      case ui::cc::Key::Night:
        value = TILE_NIGHT;
        break;
      case ui::cc::Key::Touch:
        value = TILE_TOUCH;
        page = SettingPage::Controls;
        break;
      case ui::cc::Key::Rotate:
        value = TILE_ROTATE;
        page = SettingPage::Reading;
        break;
      case ui::cc::Key::Refresh:
        // An action, never "on": its long-press page holds the refresh frequency.
        value = TILE_REFRESH;
        break;
    }
    screen.frame().hit(hitRect(l.keyCells[i]), action, value, fui::InputTouch);
    cell(l.keyCells[i], page);
  }

  for (int i = 0; i < l.sliderCount; ++i) {
    screen.frame().hit(hitRect(l.sliderIcon[i]), ACTION_SLIDER_ICON, static_cast<int16_t>(i), fui::InputTouch);
    screen.frame().hit(hitRect(l.sliderTouch[i]), ACTION_SLIDER, static_cast<int16_t>(i),
                       fui::InputTouch | fui::InputDrag);
  }

  if (l.card) {
    screen.frame().hit(hitRect(l.cardRect), ACTION_NP_OPEN, 0, fui::InputTouch);
    screen.frame().hit(hitRect(l.chip), ACTION_HEADSET, 0, fui::InputTouch);
    cell(l.chip, SettingPage::Bluetooth);
    const bool podcast = np_.source == nowplaying::Source::Podcast;
    screen.frame().hit(hitRect(l.prev), ACTION_NP,
                       static_cast<int16_t>(podcast ? nowplaying::Command::SkipBack : nowplaying::Command::Previous),
                       fui::InputTouch);
    screen.frame().hit(hitRect(l.play), ACTION_NP, static_cast<int16_t>(nowplaying::Command::TogglePlay),
                       fui::InputTouch);
    screen.frame().hit(hitRect(l.next), ACTION_NP,
                       static_cast<int16_t>(podcast ? nowplaying::Command::SkipForward : nowplaying::Command::Next),
                       fui::InputTouch);
  }
  if (l.notice) screen.frame().hit(hitRect(l.noticeRect), ACTION_RECORDS, 0, fui::InputTouch);
  keyCount = static_cast<uint8_t>(cells);

  // Empty space under the content, the grabber, and everything below the sheet close the panel (as
  // do a swipe up, Back or Home).
  const int w = l.width, h = l.height;
  const int closeTop = l.contentEnd + kCloseGap;
  if (panelBottom > closeTop) {
    screen.frame().hit(hitRect(Rect{0, closeTop, w, panelBottom - closeTop}), ACTION_CLOSE, 0, fui::InputTouch);
  }
  if (h > panelBottom) {
    screen.frame().hit(hitRect(Rect{0, panelBottom, w, h - panelBottom}), ACTION_CLOSE, 0, fui::InputTouch);
  }
}

void FrontlightPanelActivity::render(RenderLock&&) {
#if BOBO_BUTTON_UI
  renderPage();
  renderer.displayBuffer(cleanRefreshPending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanRefreshPending = false;
  return;
#endif
  // Model and layout first; the edge reads the page still in the framebuffer, then the sheet covers it.
  buildModel();
  layout_ = ui::cc::layout(renderer, model_);
  if (backdropPending_) {
    backdropPending_ = false;
    makeBackdrop();  // the frame still holds the page the panel opened over
  }
  // 系统动画: the first frame slides the sheet down over the page the glass shows (openedOver_, else a copy now).
  const bool slide = animateOpen_ && sheetSlides();
  animateOpen_ = false;
  HalMemory::PsramBuffer slideFrom;
  if (slide && !openedOver_) {
    slideFrom = HalMemory::allocatePsram(renderer.getBufferSize());
    if (slideFrom) memcpy(slideFrom.get(), renderer.getFrameBuffer(), renderer.getBufferSize());
  }
  if (openedOver_) memcpy(renderer.getFrameBuffer(), openedOver_.get(), renderer.getBufferSize());
  panelBottom = std::max(panelBottom, computePanelBottom(layout_));
  layBackdrop();

  renderUi();
  if (slide) slideSheet(openedOver_ ? openedOver_.get() : slideFrom.get(), /*opening=*/true);

  // A key that rewrote the whole frame (night mode) re-drives every pixel
  // once; ordinary repaints stay on the fast path. HALF: strong enough to
  // flip the whole frame's polarity without the FULL waveform's blackout
  // flash. Any faint residue clears with the panel's refresh key or the next
  // scheduled clean refresh. Everything else (a switch, a slider, the card's
  // clock) only changes its own pixels, so the fast waveform stays local to them.
  renderer.displayBuffer(cleanRefreshPending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanRefreshPending = false;
}

void FrontlightPanelActivity::makeBackdrop() {
  openedOver_.reset();
  frostedPage_.reset();
  sheet_.reset();
  baked_ = false;
  const bool frost = SETTINGS.controlCenterFrost != 0;
  const bool raised = SETTINGS.controlCenter3d != 0;
  if (!frost && !raised) return;  // the plain sheet over the page as it is
  uint8_t* frame = renderer.getFrameBuffer();
  const size_t bytes = renderer.getBufferSize();
  if (!frame || bytes == 0) return;
  HalMemory::PsramBuffer page = HalMemory::allocatePsram(bytes);
  if (!page) return;  // no PSRAM to spare: no frost, the shadows drawn every frame
  if (frost) {
    HalMemory::PsramBuffer frosted = HalMemory::allocatePsram(bytes);
    if (frosted) {
      renderer.flattenUiInk();  // the page's own anti-aliased text into the frame, black
      memcpy(page.get(), frame, bytes);
      if (ui::frost::frostScreen(renderer, ui::frost::Glass::Card)) {
        memcpy(frosted.get(), frame, bytes);
        frostedPage_ = std::move(frosted);
      }
    }
  }
  if (!frostedPage_) memcpy(page.get(), frame, bytes);
  memcpy(frame, page.get(), bytes);
  openedOver_ = std::move(page);
  if (raised) sheet_ = HalMemory::allocatePsram(bytes);
}

// The frame holds openedOver_: the frosted page goes below the sheet's edge, and the white sheet with the raised
// controls' shadows (drawn again only for a new layout: a card or a notice came or went) above it.
void FrontlightPanelActivity::layBackdrop() {
  model_.sheetLaid = false;
  const int h = renderer.getScreenHeight();
  uint8_t* frame = renderer.getFrameBuffer();
  const size_t bytes = renderer.getBufferSize();
  if (sheet_ && openedOver_ && model_.raised && (!baked_ || !ui::cc::sameShapes(bakedLayout_, layout_))) {
    renderer.fillRect(0, 0, layout_.width, layout_.height, false);
    ui::cc::drawShadows(renderer, model_, layout_);
    memcpy(sheet_.get(), frame, bytes);
    memcpy(frame, openedOver_.get(), bytes);
    bakedLayout_ = layout_;
    baked_ = true;
  }
  if (frostedPage_ && panelBottom < h) ui::frost::copyRows(renderer, frostedPage_.get(), panelBottom, h);
  if (sheet_ && baked_ && model_.raised) {
    ui::frost::copyRows(renderer, sheet_.get(), 0, panelBottom);
    model_.sheetLaid = true;
  }
}

#if BOBO_BUTTON_UI
namespace {

const char* refreshFreqLabel(const uint8_t value) {
  static constexpr StrId kLabels[] = {StrId::STR_PAGES_1,  StrId::STR_PAGES_5,  StrId::STR_PAGES_10,
                                      StrId::STR_PAGES_15, StrId::STR_PAGES_30, StrId::STR_NEVER};
  static_assert(sizeof(kLabels) / sizeof(kLabels[0]) == CrossPointSettings::REFRESH_FREQUENCY_COUNT);
  const uint8_t idx =
      value < CrossPointSettings::REFRESH_FREQUENCY_COUNT ? value : CrossPointSettings::REFRESH_15;
  return I18N.get(kLabels[idx]);
}

const char* sleepScreenLabel(const uint8_t value) {
  static constexpr StrId kLabels[] = {
      StrId::STR_DARK,         StrId::STR_LIGHT,       StrId::STR_CUSTOM,          StrId::STR_COVER,
      StrId::STR_COVER_CUSTOM, StrId::STR_NONE_OPT,    StrId::STR_QUICK_RESUME,    StrId::STR_TRANSPARENT,
      StrId::STR_BOBO_WALLPAPER, StrId::STR_SLEEP_TODAY};
  static_assert(sizeof(kLabels) / sizeof(kLabels[0]) == CrossPointSettings::SLEEP_SCREEN_MODE_COUNT);
  const uint8_t idx =
      value < CrossPointSettings::SLEEP_SCREEN_MODE_COUNT ? value : CrossPointSettings::TODAY_PAGE;
  return I18N.get(kLabels[idx]);
}

void formatSleepTimeout(const uint8_t minutes, char* out, const size_t size) {
  if (minutes >= CrossPointSettings::SLEEP_TIMEOUT_NEVER_MINUTES) {
    snprintf(out, size, "%s", tr(STR_SLEEP_NEVER));
    return;
  }
  const unsigned clamped = std::max<unsigned>(minutes, CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES);
  snprintf(out, size, tr(STR_SLEEP_TIMER_VALUE_FORMAT), clamped);
}

}  // namespace

const char* FrontlightPanelActivity::confirmLabel(const int focus) const {
  const ui::cc::Item item = ui::cc::kPageItems[std::clamp(focus, 0, ui::cc::kPageItemCount - 1)];
  switch (item) {
    case ui::cc::Item::Wifi:
      return SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE ? tr(STR_CC_KEY_OFF)
                                                                                     : tr(STR_CC_KEY_ON);
    case ui::cc::Item::Saver:
      return SETTINGS.powerSaver ? tr(STR_CC_KEY_OFF) : tr(STR_CC_KEY_ON);
    case ui::cc::Item::Night:
      return SETTINGS.screenInverted ? tr(STR_CC_KEY_OFF) : tr(STR_CC_KEY_ON);
    case ui::cc::Item::Rotate:
      return (SETTINGS.orientation % 2) ? tr(STR_PORTRAIT) : tr(STR_CC_ROTATE);
    case ui::cc::Item::Refresh:
      return tr(STR_CC_REFRESH);
    case ui::cc::Item::FullRefresh:
    case ui::cc::Item::AutoSleep:
    case ui::cc::Item::SleepScreen:
      return tr(STR_CC_KEY_ADJUST);
  }
  return tr(STR_SELECT);
}

void FrontlightPanelActivity::buildPage(const int focus, const bool adjusting) {
  ui::cc::Page p{};
  p.title = tr(STR_CC_TITLE);
  p.titleHint = tr(STR_CC_BACK_CLOSES);
  p.section = tr(STR_CC_SECTION_SCREEN);
  p.focus = std::clamp(focus, 0, ui::cc::kPageItemCount - 1);
  p.adjusting = adjusting;
  p.adjustHint = tr(STR_CC_ADJUST_HINT);
  p.note = (!Frontlight.present() && !voice::VoiceAudio::supported()) ? tr(STR_CC_NO_LIGHT_NOTE) : nullptr;
  p.cellGlyph = &cellular::drawGlyph;
  p.cellGlyphW = cellular::kGlyphW;
  p.cellGlyphH = cellular::kGlyphH;

  const ui::cc::Item focusedItem = ui::cc::kPageItems[p.focus];
  const auto add = [&p](const ui::cc::Entry& e) {
    if (p.count < ui::cc::kPageItemCount) p.entries[p.count++] = e;
  };

  for (int i = 0; i < ui::cc::kPageItemCount; ++i) {
    switch (ui::cc::kPageItems[i]) {
      case ui::cc::Item::Wifi: {
        const bool online = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE;
        const bool cellPossible = cellular::present() || !cellular::known();
        if (online && cellular::selected()) {
          add(ui::cc::Entry{ui::cc::Item::Wifi, true, ui::cc::TileGlyph::Cellular, tr(STR_CELL_KEY), cellState()});
        } else if (!online) {
          add(ui::cc::Entry{ui::cc::Item::Wifi, false, ui::cc::TileGlyph::WifiOff, tr(STR_CC_WIFI_NAME),
                            tr(STR_CC_LINK_OFF)});
        } else if (SETTINGS.netTransport == 1 && !cellPossible) {
          add(ui::cc::Entry{ui::cc::Item::Wifi, true, ui::cc::TileGlyph::Wifi, tr(STR_CC_WIFI_NAME),
                            tr(STR_CELL_NO_MODULE)});
        } else if (bobo::net::wifi::connected()) {
          snprintf(wifiName_, sizeof(wifiName_), "%s", bobo::net::wifi::ssid().c_str());
          add(ui::cc::Entry{ui::cc::Item::Wifi, true, ui::cc::TileGlyph::Wifi,
                            wifiName_[0] ? wifiName_ : tr(STR_CC_WIFI_NAME), tr(STR_CC_LINK_ON)});
        } else {
          add(ui::cc::Entry{ui::cc::Item::Wifi, true, ui::cc::TileGlyph::Wifi, tr(STR_CC_WIFI_NAME),
                            tr(STR_CC_LINK_NONE)});
        }
        break;
      }
      case ui::cc::Item::Saver: {
        const bool on = SETTINGS.powerSaver != 0;
        add(ui::cc::Entry{ui::cc::Item::Saver, on, ui::cc::TileGlyph::Wifi, tr(STR_POWER_SAVER),
                          on ? tr(STR_CC_STATE_ON) : tr(STR_CC_STATE_OFF)});
        break;
      }
      case ui::cc::Item::Night: {
        const bool on = SETTINGS.screenInverted != 0;
        add(ui::cc::Entry{ui::cc::Item::Night, on, ui::cc::TileGlyph::Wifi, tr(STR_NIGHT_MODE),
                          on ? tr(STR_CC_STATE_ON) : tr(STR_CC_STATE_OFF)});
        break;
      }
      case ui::cc::Item::Rotate: {
        const bool landscape = (SETTINGS.orientation % 2) != 0;
        snprintf(rowValues_[0], sizeof(rowValues_[0]), "%s", landscape ? tr(STR_CC_ROTATE) : tr(STR_PORTRAIT));
        add(ui::cc::Entry{ui::cc::Item::Rotate, landscape, ui::cc::TileGlyph::Wifi, tr(STR_ORIENTATION),
                          rowValues_[0]});
        break;
      }
      case ui::cc::Item::Refresh:
        add(ui::cc::Entry{ui::cc::Item::Refresh, false, ui::cc::TileGlyph::Wifi, tr(STR_CC_REFRESH),
                          tr(STR_CC_REFRESH_HINT)});
        break;
      case ui::cc::Item::FullRefresh: {
        const uint8_t v =
            (adjusting && focusedItem == ui::cc::Item::FullRefresh) ? adjustValue_ : SETTINGS.refreshFrequency;
        snprintf(rowValues_[1], sizeof(rowValues_[1]), "%s", refreshFreqLabel(v));
        add(ui::cc::Entry{ui::cc::Item::FullRefresh, false, ui::cc::TileGlyph::Wifi, tr(STR_CC_FULL_REFRESH),
                          rowValues_[1]});
        break;
      }
      case ui::cc::Item::AutoSleep: {
        const uint8_t v =
            (adjusting && focusedItem == ui::cc::Item::AutoSleep) ? adjustValue_ : SETTINGS.sleepTimeoutMinutes;
        formatSleepTimeout(v, rowValues_[2], sizeof(rowValues_[2]));
        add(ui::cc::Entry{ui::cc::Item::AutoSleep, false, ui::cc::TileGlyph::Wifi, tr(STR_CC_AUTO_SLEEP),
                          rowValues_[2]});
        break;
      }
      case ui::cc::Item::SleepScreen: {
        const uint8_t v =
            (adjusting && focusedItem == ui::cc::Item::SleepScreen) ? adjustValue_ : SETTINGS.sleepScreen;
        snprintf(rowValues_[3], sizeof(rowValues_[3]), "%s", sleepScreenLabel(v));
        add(ui::cc::Entry{ui::cc::Item::SleepScreen, false, ui::cc::TileGlyph::Wifi, tr(STR_SLEEP_SCREEN),
                          rowValues_[3]});
        break;
      }
    }
  }

  page_ = p;
}

void FrontlightPanelActivity::renderPage() {
  const int focus = focus_;
  const bool adjusting = adjusting_;
  int viewTop = 0, viewRight = 0, viewBottom = 0, viewLeft = 0;
  renderer.getOrientedViewableTRBL(&viewTop, &viewRight, &viewBottom, &viewLeft);
  const int bottom = renderer.getScreenHeight() - viewBottom - UITheme::getInstance().getMetrics().buttonHintsHeight;
  renderer.clearScreen();
  buildPage(focus, adjusting);
  ui::cc::drawPage(renderer, page_, bottom);
  const auto labels = adjusting
                          ? mappedInput.mapLabels(tr(STR_CANCEL), tr(STR_DONE), tr(STR_CC_KEY_LESS), tr(STR_CC_KEY_MORE))
                          : mappedInput.mapLabels(tr(STR_CC_KEY_BACK), confirmLabel(focus), tr(STR_CC_KEY_PREV),
                                                  tr(STR_CC_KEY_NEXT));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void FrontlightPanelActivity::moveFocus(const int delta) {
  constexpr int n = ui::cc::kPageItemCount;
  focus_ = static_cast<uint8_t>((static_cast<int>(focus_) + n + (delta % n)) % n);
  requestUpdate();
}

void FrontlightPanelActivity::toggleNetwork() {
  const bool online = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE;
  const bool cellPossible = cellular::present() || !cellular::known();
  const fui::ActionEvent unused{};
  if (!online)
    onWifiOnlineEvent(unused, this);
  else if (cellular::selected() || !cellPossible)
    onWifiOfflineEvent(unused, this);
  else
    onCellOnEvent(unused, this);
}

void FrontlightPanelActivity::activateFocus() {
  const ui::cc::Item item = ui::cc::kPageItems[std::clamp<int>(focus_, 0, ui::cc::kPageItemCount - 1)];
  switch (item) {
    case ui::cc::Item::Wifi:
      toggleNetwork();
      break;
    case ui::cc::Item::Saver:
      runTile(TILE_SAVER);
      break;
    case ui::cc::Item::Night:
      runTile(TILE_NIGHT);
      break;
    case ui::cc::Item::Rotate:
      runTile(TILE_ROTATE);
      break;
    case ui::cc::Item::Refresh:
      runTile(TILE_REFRESH);
      break;
    case ui::cc::Item::FullRefresh:
      adjustValue_ = SETTINGS.refreshFrequency < CrossPointSettings::REFRESH_FREQUENCY_COUNT
                         ? SETTINGS.refreshFrequency
                         : CrossPointSettings::REFRESH_15;
      adjusting_ = true;
      requestUpdate();
      break;
    case ui::cc::Item::AutoSleep:
      adjustValue_ = std::clamp<uint8_t>(SETTINGS.sleepTimeoutMinutes, CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES,
                                         CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES);
      adjusting_ = true;
      requestUpdate();
      break;
    case ui::cc::Item::SleepScreen:
      adjustValue_ = SETTINGS.sleepScreen < CrossPointSettings::SLEEP_SCREEN_MODE_COUNT ? SETTINGS.sleepScreen
                                                                                        : CrossPointSettings::TODAY_PAGE;
      adjusting_ = true;
      requestUpdate();
      break;
  }
}

void FrontlightPanelActivity::stepAdjust(const int delta) {
  const ui::cc::Item item = ui::cc::kPageItems[std::clamp<int>(focus_, 0, ui::cc::kPageItemCount - 1)];
  switch (item) {
    case ui::cc::Item::FullRefresh: {
      constexpr int n = CrossPointSettings::REFRESH_FREQUENCY_COUNT;
      adjustValue_ = static_cast<uint8_t>((static_cast<int>(adjustValue_) + n + (delta % n)) % n);
      requestUpdate();
      break;
    }
    case ui::cc::Item::AutoSleep: {
      const int next = std::clamp<int>(static_cast<int>(adjustValue_) + delta,
                                       CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES,
                                       CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES);
      if (next == adjustValue_) return;
      adjustValue_ = static_cast<uint8_t>(next);
      requestUpdate();
      break;
    }
    case ui::cc::Item::SleepScreen: {
      constexpr int n = CrossPointSettings::SLEEP_SCREEN_MODE_COUNT;
      adjustValue_ = static_cast<uint8_t>((static_cast<int>(adjustValue_) + n + (delta % n)) % n);
      requestUpdate();
      break;
    }
    default:
      break;
  }
}

void FrontlightPanelActivity::endAdjust(const bool save) {
  if (save) {
    const ui::cc::Item item = ui::cc::kPageItems[std::clamp<int>(focus_, 0, ui::cc::kPageItemCount - 1)];
    bool changed = false;
    switch (item) {
      case ui::cc::Item::FullRefresh:
        if (SETTINGS.refreshFrequency != adjustValue_) {
          SETTINGS.refreshFrequency = adjustValue_;
          changed = true;
        }
        break;
      case ui::cc::Item::AutoSleep:
        if (SETTINGS.sleepTimeoutMinutes != adjustValue_) {
          SETTINGS.sleepTimeoutMinutes = adjustValue_;
          changed = true;
        }
        break;
      case ui::cc::Item::SleepScreen:
        if (SETTINGS.sleepScreen != adjustValue_) {
          SETTINGS.sleepScreen = adjustValue_;
          changed = true;
        }
        break;
      default:
        break;
    }
    if (changed) SETTINGS.saveToFile();
  }
  adjusting_ = false;
  requestUpdate();
}

void FrontlightPanelActivity::pageLoop() {
  using Button = MappedInputManager::Button;
  if (adjusting_) {
    if (mappedInput.wasReleased(Button::Back)) {
      endAdjust(false);
      return;
    }
    if (mappedInput.wasReleased(Button::Confirm)) {
      endAdjust(true);
      return;
    }
    buttonNavigator.onPressAndContinuous({Button::Left, Button::Up}, [this] { stepAdjust(-1); });
    buttonNavigator.onPressAndContinuous({Button::Right, Button::Down}, [this] { stepAdjust(1); });
    return;
  }

  if (mappedInput.wasReleased(Button::Back)) {
    close();
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm)) {
    activateFocus();
    return;
  }
  buttonNavigator.onPressAndContinuous({Button::Left, Button::Up}, [this] { moveFocus(-1); });
  buttonNavigator.onPressAndContinuous({Button::Right, Button::Down}, [this] { moveFocus(1); });
}
#endif  // BOBO_BUTTON_UI

std::unique_ptr<Activity> makeControlCenter(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<FrontlightPanelActivity>(renderer, mappedInput);
}
