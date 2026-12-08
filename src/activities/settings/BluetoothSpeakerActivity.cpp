#include "BluetoothSpeakerActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "audio/BluetoothAudio.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/icons/bluetoothSceneIcons.h"
#include "fontIds.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace fui = freeink::ui;
namespace chrome = ui::chrome;

namespace {
constexpr uint32_t kIdleExitMs = 10 * 60 * 1000;
constexpr int kSide = ui::pick(24, 30);
constexpr int kRing = ui::pick(232, 310);  // the circle around the speaker
constexpr int kRingStroke = ui::pick(3, 4);
constexpr int kButtonH = ui::pick(56, 72);
constexpr int kButtonGap = ui::pick(16, 20);
constexpr int kLineGap = ui::pick(14, 18);

fui::Rect fuiRect(const Rect& r) {
  return fui::Rect{static_cast<int16_t>(r.x), static_cast<int16_t>(r.y), static_cast<int16_t>(r.width),
                   static_cast<int16_t>(r.height)};
}
}  // namespace

BluetoothSpeakerActivity::BluetoothSpeakerActivity(GfxRenderer& renderer, MappedInputManager& input)
    : Activity("BluetoothSpeaker", renderer, input), UiAppHost(renderer) {}

void BluetoothSpeakerActivity::onEnter() {
  Activity::onEnter();
  established_ = false;
  idleSince_ = bobo::time::millis();
  bt::enterSpeaker();
  seenRevision_ = bt::revision();
  resetUi();
  app.on(
      ACTION_PLAY, [](const fui::ActionEvent&, void*) { bt::playPause(); }, this);
  app.on(
      ACTION_EXIT, [](const fui::ActionEvent&, void* ctx) { static_cast<BluetoothSpeakerActivity*>(ctx)->leave(); },
      this);
  app.setScreen(&BluetoothSpeakerActivity::sceneScreen, this);
  requestUpdate();
}

void BluetoothSpeakerActivity::onExit() {
  if (bt::mode() == bt::Mode::Speaker || !established_) bt::exitSpeaker();
  Activity::onExit();
}

bool BluetoothSpeakerActivity::preventAutoSleep() { return bt::phoneConnected(); }

void BluetoothSpeakerActivity::leave() {
  bt::exitSpeaker();
  established_ = false;
  finish();
}

void BluetoothSpeakerActivity::loop() {
  const uint32_t revision = bt::revision();
  if (revision != seenRevision_) {
    seenRevision_ = revision;
    const bool speaker = bt::mode() == bt::Mode::Speaker;
    if (speaker) {
      established_ = true;
    } else if (established_) {
      // Something else took the module (a voice chat): nothing to show.
      established_ = false;
      finish();
      return;
    }
    requestUpdate();
  }
  if (bt::phoneConnected()) idleSince_ = bobo::time::millis();
  if (bobo::time::millis() - idleSince_ >= kIdleExitMs) {
    leave();
    return;
  }

  if (routeTouch(mappedInput)) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    leave();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) bt::playPause();
}

void BluetoothSpeakerActivity::sceneScreen(UiScreen& screen, void* user) {
  static_cast<BluetoothSpeakerActivity*>(user)->buildScene(screen);
}

void BluetoothSpeakerActivity::buildScene(UiScreen& screen) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int top = metrics.topPadding + metrics.headerHeight;
  const bool ready = bt::mode() == bt::Mode::Speaker;
  const bool phone = bt::phoneConnected();

  // The speaker in a ring: solid when a phone is connected.
  const int ringY = top + ui::pick(84, 110);
  const int cx = w / 2;
  const int cy = ringY + kRing / 2;
  if (phone) {
    chrome::fillCircle(renderer, cx - kRing / 2, ringY, kRing, true);
  } else {
    chrome::strokeCircle(renderer, cx - kRing / 2, ringY, kRing, kRingStroke, true);
  }
  const auto& icon = icon_btscene_speaker;
  screen.target().bitmap(
      fui::Rect{static_cast<int16_t>(cx - icon.w / 2), static_cast<int16_t>(cy - icon.h / 2),
                static_cast<int16_t>(icon.w), static_cast<int16_t>(icon.h)},
      fui::bitmapFromIcon(icon), fui::BitmapMode::Contain,
      fui::Paint::solid(phone ? fui::Color::White : fui::Color::Black));

  // State, then how to connect.
  int y = ringY + kRing + ui::pick(40, 52);
  const char* state = !ready ? tr(STR_BT_SPEAKER_STARTING)
                      : phone ? tr(STR_BT_SPEAKER_PHONE)
                              : tr(STR_BT_SPEAKER_WAITING);
  renderer.drawCenteredText(UI_12_FONT_ID, y, state, true, EpdFontFamily::BOLD);
  y += renderer.getLineHeight(UI_12_FONT_ID) + kLineGap;

  char hint[96];
  const char* name = bt::speakerName();
  if (name[0])
    snprintf(hint, sizeof(hint), tr(STR_BT_SPEAKER_HINT_FMT), name);
  else
    snprintf(hint, sizeof(hint), "%s", tr(STR_BT_SPEAKER_HINT));
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  for (const auto& line : renderer.wrappedText(UI_10_FONT_ID, hint, w - kSide * 2, 2)) {
    renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str());
    y += lineH;
  }
  if (!phone) {
    y += kLineGap / 2;
    renderer.drawCenteredText(SMALL_FONT_ID, y, tr(STR_BT_SPEAKER_IDLE_HINT));
  }

  // 播放 / 暂停 and 退出 at the bottom.
  const int buttonsY = h - metrics.buttonHintsHeight - kButtonH - ui::pick(40, 52);
  const int bw = (w - kSide * 2 - kButtonGap) / 2;
  const Rect play{kSide, buttonsY, bw, kButtonH};
  const Rect exit{kSide + bw + kButtonGap, buttonsY, bw, kButtonH};
  chrome::pill(renderer, play, UI_12_FONT_ID, tr(STR_BT_PLAY_PAUSE), false);
  chrome::pill(renderer, exit, UI_12_FONT_ID, tr(STR_BT_EXIT), true);
  if (ready) screen.frame().hit(fuiRect(play), ACTION_PLAY, 0, fui::InputTouch);
  screen.frame().hit(fuiRect(exit), ACTION_EXIT, 0, fui::InputTouch);
}

void BluetoothSpeakerActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_BT_SPEAKER_TITLE));
  renderUi();
  renderer.displayBuffer();
}
