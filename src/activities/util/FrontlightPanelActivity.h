#pragma once

#include <HalMemory.h>

#include <memory>

#include "ControlCenterUi.h"
#include "CrossPointSettings.h"
#include "activities/Activity.h"
#include "audio/NowPlaying.h"
#include "components/ButtonDevice.h"
#include "components/UiAppHost.h"
#include "util/ButtonNavigator.h"
#if BOBO_BUTTON_UI
#include "ControlCenterButtonUi.h"
#endif

// The control center (the historical name stays): a sheet pulled down from the top edge. State and
// input live here; ControlCenterUi draws it.
class FrontlightPanelActivity final : public Activity, private UiAppHost {
  ButtonNavigator buttonNavigator;

  uint8_t brightness = 60;
  uint8_t warmth = 50;
  bool lightOn = false;
  // lightOn is seeded from the live hardware state (Frontlight.isOn()), which
  // legitimately diverges from the saved SETTINGS.frontlightOn preference —
  // e.g. after a wake with frontlightRestoreOnWake off, the light stays off
  // live while the saved "was on" preference is deliberately kept (see
  // main.cpp's restoreLightOn). brightness/warmth have no such divergence
  // (always restored unconditionally on boot), so only lightOn needs a
  // touched-by-the-user flag: onExit() must not persist a mirror that never
  // reflected user intent in the first place.
  bool lightOnChanged = false;
  bool draggingSlider = false;
  // The touch key toggles SETTINGS.touchReaderControls between off and this
  // remembered mode, so a Swipe or Inverted Tap user gets their mode back
  // rather than the Tap default. Seeded from the setting in onEnter().
  uint8_t touchModeRestore = CrossPointSettings::TOUCH_READER_ON;
  // The sheet's lower edge. It only moves down while the sheet is open: what was under a taller
  // sheet is gone from the framebuffer.
  int panelBottom = 0;
  // The headset tile and the volume slider follow the Bluetooth service (bt::revision()).
  uint32_t btRevision = 0;
  unsigned long taskCheckedAt_ = 0;
  char taskSnapshot_[96] = {};

  // The now-playing card: a copy of the session (taken on the loop task under the render lock),
  // re-read when its revision changes and every few seconds for the position while it plays.
  nowplaying::Snapshot np_{};
  uint32_t npRevision_ = 0;
  unsigned long npTickAt_ = 0;

  // What the render task draws: the model (its strings point into the buffers below) and the layout
  // it produced, which the loop task reads for the slider levels and the long-press cells.
  ui::cc::Model model_{};
  ui::cc::Layout layout_{};
  // PSRAM frames, null when off or short of memory. openedOver_: the page the panel opened over; every frame
  // starts from it. frostedPage_ (SETTINGS.controlCenterFrost): that page frosted, laid under the sheet's edge.
  // sheet_ (SETTINGS.controlCenter3d): the white sheet with the raised controls' shadows, for the layout they were
  // drawn for (bakedLayout_). Without it a raised sheet draws its shadows every frame.
  HalMemory::PsramBuffer openedOver_;
  HalMemory::PsramBuffer frostedPage_;
  HalMemory::PsramBuffer sheet_;
  ui::cc::Layout bakedLayout_{};
  bool baked_ = false;
  bool backdropPending_ = false;
  void makeBackdrop();
  void layBackdrop();
  // 系统动画 (components/DisplayAnim.h): the sheet slides down on the first frame and back up on close().
  bool animateOpen_ = false;
  bool closing_ = false;
  bool sheetSlides() const;
  void slideSheet(const uint8_t* page, bool opening);
  char date_[48] = {};
  char wifiName_[40] = {};
  char notice_[96] = {};
  void buildModel();

  // The volume of the output in use (speaker or headset, voice::outputVolume),
  // and both stored volumes at onEnter() (onExit saves when one moved).
  uint8_t volume = 70;
  uint8_t speakerVolumeAtEnter = 70;
  uint8_t headsetVolumeAtEnter = 50;
  // Contact tracking for the sliders. contactHeld mirrors the SDK's contact
  // latch so a release edge that never arrived can be closed by hand (see loop()).
  bool contactHeld = false;
  // Set by a slider handler when the level actually moved, so a held finger
  // that sits still does not repaint the panel every frame.
  bool sliderChanged = false;

  // Cells a long-press opens a settings page from (a SettingPage value): the tiles, the round keys and
  // the card's output chip. Published by the render task, read by the loop task's long-press lookup.
  struct KeyCell {
    Rect cell;
    uint8_t page = 0;
  };
  static constexpr int kMaxKeys = 10;
  KeyCell keyCells[kMaxKeys];
  uint8_t keyCount = 0;
  // Index of the key whose cell holds (x, y), or -1.
  int keyAt(int x, int y) const;
  // A long-press on a key: its settings page. True when it navigated.
  bool handleKeyLongPress();

  static void panelScreen(UiScreen& screen, void* user);
  static void onSliderEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onSliderIconEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onTileEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onWifiOfflineEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onWifiOnlineEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onCellOnEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onNowPlayingEvent(const freeink::ui::ActionEvent& event, void* user);

  void buildPanelScreen(UiScreen& screen);
  int computePanelBottom(const ui::cc::Layout& layout) const;
  void setSlider(ui::cc::Slider slider, uint8_t level);
  void adjustVolume(int delta);
  void adjustBrightness(int delta);
  void toggleLight();
  // The volume icon: the output's volume to 0, or back to the level it had (50% when none is known).
  void toggleMute();
  void runTile(int idx);
  // The headset tile and the card's output chip: connect the last headset, or
  // disconnect; none remembered opens 添加耳机.
  void runHeadsetKey();
  void openBluetoothSettings();
  // The card: open the app the session belongs to.
  void openNowPlayingApp();
  void refreshNowPlaying();
  // Copy the panel's live brightness/warmth/lightOn into SETTINGS and save if
  // anything actually changed. onExit() runs it on every way out.
  void persistLightSettings();
  void close();

  // One-shot: a key that rewrote the whole frame (night mode) re-drives it
  // with the ghost-cleanup waveform on the next render. The refresh key does
  // not use this — it closes the panel and promotes the repaint underneath
  // instead (GfxRenderer::promoteNextRefresh).
  bool cleanRefreshPending = false;

#if BOBO_BUTTON_UI
  // Button boards: a page of focusable items (ControlCenterButtonUi) instead of the sheet. focus_
  // indexes ui::cc::kPageItems; a value row being adjusted keeps its new value in adjustValue_ until
  // 完成 saves it (取消 drops it). Written by the loop task, read by the render task.
  ui::cc::Page page_{};
  uint8_t focus_ = 0;
  bool adjusting_ = false;
  uint8_t adjustValue_ = 0;
  char rowValues_[4][48] = {};  // the value rows' readouts and the orientation tile's line
  void buildPage(int focus, bool adjusting);
  void renderPage();
  void pageLoop();
  void moveFocus(int delta);
  void activateFocus();
  void toggleNetwork();
  void stepAdjust(int delta);
  void endAdjust(bool save);
  const char* confirmLabel(int focus) const;
#endif

 public:
  explicit FrontlightPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  bool buffersInputDuringRender() const override { return true; }
  // A finger resting on a slider is an adjustment, not a long-press: only a
  // hold on a tile, a round key or the output chip is captured (it opens that settings page).
  bool capturesScreenLongPress() const override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override;
  bool allowsArcMenu() const override { return false; }  // the control center is itself an overlay
};

// The control center as an ordinary screen, for the screens that open it without touch (the button
// boards' home tile):
//   if (auto cc = makeControlCenter(renderer, mappedInput)) activityManager.pushActivity(std::move(cc));
// or startActivityForResult(std::move(cc), ...). Back closes it and the screen under it repaints.
// Null when out of memory.
std::unique_ptr<Activity> makeControlCenter(GfxRenderer& renderer, MappedInputManager& mappedInput);
