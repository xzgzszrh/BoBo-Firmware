#pragma once

#include <BoardConfig.h>
#include "apps/WeReadInstall.h"
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <SdCardFontRegistry.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "HomeButtonSettings.h"
#include "ReaderFontSizes.h"
#include "activities/settings/SettingsActivity.h"
#include "ai/VoiceAudio.h"
#include "audio/BluetoothAudio.h"
#include "components/ButtonDevice.h"
#include "components/DisplayAnim.h"
#include "network/Cellular.h"

// Build the font family setting: the font registry's families, the built-in
// one first, then those downloaded to the SD card from the cloud font library.
// The selection persists as SETTINGS.sdFontFamilyName (saved manually in
// CrossPointSettings::toJson); the ENUM contract with the web UI is index-based.
inline SettingInfo buildFontFamilySetting(const SdCardFontRegistry* registry) {
  // Captured by copy: getSettingsList() returns by value and the lambdas outlive
  // this call, so they must not reference the registry.
  std::vector<std::string> names;
  std::vector<std::string> labels;  // shown; names stay the stored/directory form
  if (registry) {
    const auto& families = registry->getFamilies();
    names.reserve(families.size());
    labels.reserve(families.size());
    for (const SdCardFontFamilyInfo& f : families) {
      names.push_back(f.name);
      labels.emplace_back(f.label());
    }
  }
  if (names.empty()) {
    names.emplace_back(CrossPointSettings::DEFAULT_SD_FONT_FAMILY);
    labels.emplace_back(CrossPointSettings::DEFAULT_SD_FONT_FAMILY);
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_FAMILY;
  s.type = SettingType::ENUM;
  s.enumStringValues = labels;
  s.key = "fontFamily";
  s.page = SettingPage::Text;

  s.valueGetter = [names]() -> uint8_t {
    for (int i = 0; i < static_cast<int>(names.size()); i++) {
      if (names[i] == SETTINGS.sdFontFamilyName) return static_cast<uint8_t>(i);
    }
    return 0;
  };

  s.valueSetter = [names](uint8_t v) {
    if (v >= names.size()) return;
    strncpy(SETTINGS.sdFontFamilyName, names[v].c_str(), sizeof(SETTINGS.sdFontFamilyName) - 1);
    SETTINGS.sdFontFamilyName[sizeof(SETTINGS.sdFontFamilyName) - 1] = '\0';
  };

  return s;
}

// Build the font size setting dynamically: the options are the point sizes the
// active family actually ships, so an SD family built at 10/12/14 offers three
// sizes and a family built at 8..18 offers six. The selected point size persists
// in SETTINGS.fontPointSize (saved/loaded manually in CrossPointSettings::
// toJson/fromJson — the generic loop skips dynamic entries), while the ENUM
// contract shared with the web UI stays index-based.
inline SettingInfo buildFontSizeSetting(const SdCardFontRegistry* registry) {
  // Captured by copy: getSettingsList() returns by value and the lambdas outlive
  // this call, so they must not reference the registry.
  const std::vector<uint8_t> sizes = readerFontPointSizes(registry, SETTINGS.sdFontFamilyName);

  // "pt" is deliberately not translated — see the matching note in
  // TextSettingsActivity::rebuildSizeList().
  std::vector<std::string> labels;
  labels.reserve(sizes.size());
  for (const uint8_t pt : sizes) {
    labels.push_back(std::to_string(pt) + " pt");
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_SIZE;
  s.type = SettingType::ENUM;
  s.enumStringValues = std::move(labels);
  s.key = "fontSize";
  s.page = SettingPage::Text;

  s.valueGetter = [sizes]() -> uint8_t {
    const uint8_t pt = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
    for (int i = 0; i < static_cast<int>(sizes.size()); i++) {
      if (sizes[i] == pt) return static_cast<uint8_t>(i);
    }
    return 0;
  };

  s.valueSetter = [sizes](uint8_t v) {
    if (v < sizes.size()) SETTINGS.fontPointSize = sizes[v];
  };

  return s;
}

// Indexed by CrossPointSettings::LONG_PRESS_MENU_FUNCTION.
inline std::vector<StrId> buildLongPressMenuValues() {
  static constexpr StrId VALUES[] = {StrId::STR_DISABLED, StrId::STR_BOOKMARK_OPTION, StrId::STR_READER_MENU};
  static_assert(std::size(VALUES) == CrossPointSettings::LONG_PRESS_MENU_FUNCTION_COUNT);
  const size_t count = bobo::input::boardHasHomeKey() ? std::size(VALUES) : std::size(VALUES) - 1;
  return {VALUES, VALUES + count};
}

// The settings table: every user setting once, on the page that shows it, in
// page order. The device pages (SettingsActivity), the web settings page (one
// card per page) and settings.json (CrossPointSettings::toJson/fromJson, keyed
// entries with a valuePtr) all read it. Entries on SettingPage::None are
// persisted only. Rows without a key are device-only (links and actions);
// Heading entries label the rows after them on the device pages.
//
// Built once; settingOnBoard() and settingShown() filter it per board.
inline std::vector<SettingInfo> buildSettingsTable() {
  // Entries are pushed one at a time: as one braced list, all ~130 SettingInfo
  // temporaries lived on the caller's stack at once (~23 KB of loopTask's 24 KB at
  // boot, from CrossPointSettings::fromJson; an interrupt then hit the canary).
  return [] {
    using P = SettingPage;
    using A = SettingAction;
    // Enum settings are persisted as numeric values. Assign these labels by enum
    // value so a reordered menu or enum cannot silently swap their behavior.
    std::vector<StrId> sleepScreenValues(CrossPointSettings::SLEEP_SCREEN_MODE_COUNT);
    sleepScreenValues[CrossPointSettings::DARK] = StrId::STR_DARK;
    sleepScreenValues[CrossPointSettings::LIGHT] = StrId::STR_LIGHT;
    sleepScreenValues[CrossPointSettings::CUSTOM] = StrId::STR_CUSTOM;
    sleepScreenValues[CrossPointSettings::COVER] = StrId::STR_COVER;
    sleepScreenValues[CrossPointSettings::COVER_CUSTOM] = StrId::STR_COVER_CUSTOM;
    sleepScreenValues[CrossPointSettings::BLANK] = StrId::STR_NONE_OPT;
    sleepScreenValues[CrossPointSettings::QUICK_RESUME] = StrId::STR_QUICK_RESUME;
    sleepScreenValues[CrossPointSettings::TRANSPARENT_CUSTOM] = StrId::STR_TRANSPARENT;
    sleepScreenValues[CrossPointSettings::BOBO_WALLPAPER] = StrId::STR_BOBO_WALLPAPER;
    sleepScreenValues[CrossPointSettings::TODAY_PAGE] = StrId::STR_SLEEP_TODAY;

    std::vector<StrId> statusBarClockValues(CrossPointSettings::STATUS_BAR_CLOCK_MODE_COUNT);
    statusBarClockValues[CrossPointSettings::STATUS_BAR_CLOCK_HIDE] = StrId::STR_HIDE;
    statusBarClockValues[CrossPointSettings::STATUS_BAR_CLOCK_RIGHT] = StrId::STR_DIR_RIGHT;
    statusBarClockValues[CrossPointSettings::STATUS_BAR_CLOCK_LEFT] = StrId::STR_DIR_LEFT;

    // The Today page's focus slot and lower area, in CrossPointSettings::
    // TODAY_FOCUS / TODAY_LOWER order (the page's long-press pickers use the same).
    static constexpr StrId kTodayFocus[] = {StrId::STR_TODAY_FOCUS_AUTO, StrId::STR_TODAY_READING,
                                            StrId::STR_TODAY_FOCUS, StrId::STR_TODAY_BRIEF_TODAY};
    static_assert(std::size(kTodayFocus) == CrossPointSettings::TODAY_FOCUS_COUNT);
    static constexpr StrId kTodayLower[] = {StrId::STR_HOME3_LOWER_SCHEDULE, StrId::STR_HOME3_LOWER_APPS,
                                            StrId::STR_HOME3_LOWER_READING, StrId::STR_HOME3_LOWER_POMODORO};
    static_assert(std::size(kTodayLower) == CrossPointSettings::TODAY_LOWER_COUNT);
    // 网络 › SIM 卡, in CrossPointSettings::CELL_SIM order.
    static constexpr StrId kCellSim[] = {StrId::STR_CELL_SIM_AUTO, StrId::STR_CELL_SIM_TRAY,
                                         StrId::STR_CELL_SIM_BUILTIN};
    static_assert(std::size(kCellSim) == CrossPointSettings::CELL_SIM_COUNT);
    // 网络 › Wi-Fi 保持连接, in CrossPointSettings::WIFI_KEEP order.
    static constexpr StrId kWifiKeep[] = {StrId::STR_WIFI_KEEP_30S, StrId::STR_WIFI_KEEP_2MIN,
                                          StrId::STR_WIFI_KEEP_5MIN, StrId::STR_WIFI_KEEP_15MIN,
                                          StrId::STR_WIFI_KEEP_ALWAYS};
    static_assert(std::size(kWifiKeep) == CrossPointSettings::WIFI_KEEP_COUNT);
    // 网络 › 连接时省电, in CrossPointSettings::WIFI_SAVE order.
    static constexpr StrId kWifiSave[] = {StrId::STR_WIFI_SAVE_AUTO, StrId::STR_WIFI_SAVE_OFF,
                                          StrId::STR_WIFI_SAVE_DTIM, StrId::STR_WIFI_SAVE_MAX};
    static_assert(std::size(kWifiSave) == CrossPointSettings::WIFI_SAVE_COUNT);

    std::vector<SettingInfo> v;
    v.reserve(131);
    // --- 设置: one screen of four sections ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_GROUP_ACCOUNT, P::Root));
    v.push_back(SettingInfo::Action(StrId::STR_BOBO_ACCOUNT, P::Root, A::BoBoAccount));
    v.push_back(SettingInfo::Link(P::Root, P::Network));
    if (bt::supported()) v.push_back(SettingInfo::Action(StrId::STR_SET4_BLUETOOTH, P::Root, A::Bluetooth));
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_GROUP_AI, P::Root));
    v.push_back(SettingInfo::Action(StrId::STR_AI_ASSISTANT, P::Root, A::AiAssistant));
    v.push_back(SettingInfo::Action(StrId::STR_AI_ABILITIES, P::Root, A::AiAbilities));
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_GROUP_DEVICE, P::Root));
    v.push_back(SettingInfo::Link(P::Root, P::Display));
#if FREEINK_CAP_HAPTIC
    v.push_back(SettingInfo::Link(P::Root, P::SoundAi));
#else
    if (voice::VoiceAudio::supported()) v.push_back(SettingInfo::Link(P::Root, P::SoundAi));
#endif
    v.push_back(SettingInfo::Link(P::Root, P::Controls));
    v.push_back(SettingInfo::Link(P::Root, P::Reading));
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_GROUP_GENERAL, P::Root));
    v.push_back(SettingInfo::Link(P::Root, P::TimeLanguage));
    v.push_back(SettingInfo::Link(P::Root, P::System));

    // --- WLAN ---
    v.push_back(SettingInfo::Action(StrId::STR_SET4_WIFI_NETWORK, P::Network, A::Network));
    // Toggling it starts or stops the radio, so it stays off the web page.
    v.push_back(SettingInfo::Toggle(StrId::STR_WEREAD_NETWORK_ONLINE, &CrossPointSettings::wereadNetworkMode,
                                    "wereadNetworkMode", P::Network)
                    .withHint(StrId::STR_SET3_ONLINE_HINT)
                    .deviceOnly());
    // How long Wi-Fi stays joined after use (NetworkStartup's linger); 一直连接 holds it
    // while the screen is on. Read where it is used: a change applies at once.
    v.push_back(SettingInfo::StaticEnum(StrId::STR_WIFI_KEEP, &CrossPointSettings::wifiKeep, kWifiKeep, "wifiKeep",
                                        P::Network)
                    .withHint(StrId::STR_WIFI_KEEP_HINT));
    // 一直连接 in the reader too (main loop's lease); read where it is used.
    v.push_back(SettingInfo::Toggle(StrId::STR_WIFI_KEEP_READING, &CrossPointSettings::wifiKeepReading,
                                    "wifiKeepReading", P::Network)
                    .withHint(StrId::STR_WIFI_KEEP_READING_HINT));
    // The station's power save while joined (NetworkStartup applies it on the radio's task at once).
    v.push_back(SettingInfo::StaticEnum(StrId::STR_WIFI_SAVE, &CrossPointSettings::wifiSave, kWifiSave, "wifiSave",
                                        P::Network)
                    .withHint(StrId::STR_WIFI_SAVE_HINT));
    // --- 网络 › 4G: boards whose 4G module answered ---
    v.push_back(SettingInfo::Heading(StrId::STR_CELL_SECTION, P::Network).on(kCellBoard));
    // The control center's network key switches it too; persisted by hand (netTransport).
    v.push_back(SettingInfo::Toggle(StrId::STR_CELL_USE, &CrossPointSettings::netTransport, nullptr, P::Network)
                    .withHint(StrId::STR_CELL_USE_HINT)
                    .on(kCellBoard));
    // A change restarts a running link, so it stays off the web page.
    v.push_back(SettingInfo::StaticEnum(StrId::STR_CELL_SIM, &CrossPointSettings::cellSimSlot, kCellSim, "cellSimSlot",
                                        P::Network)
                    .on(kCellBoard)
                    .deviceOnly());
    v.push_back(SettingInfo::Action(StrId::STR_CELL_STATUS, P::Network, A::CellStatus, StrId::STR_CELL_RETRY_HINT)
                    .on(kCellBoard));

    // --- 显示与锁屏: 显示 ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_DISPLAY, P::Display));
#if FREEINK_DEVICE_METALIO_EINK4PLUS
    v.push_back(SettingInfo::Action(StrId::STR_VCOM_TITLE, P::Display, A::PanelVcom, StrId::STR_VCOM_ROW_HINT).deviceOnly());
    // 黑色深度, set on that page (PanelVcomActivity, util/PanelBlackDepth.h); persisted only. Five
    // levels (1.2-1.6 V) under a new key, so 2.5's "panelBlackDepth" (three presets) is never read as a
    // level: CrossPointSettings::fromJson migrates it once. Out of range loads as 0 (default).
    // The labels only size the enum (P::None, never listed); the page draws "1.2 V" .. "1.6 V".
    v.push_back(SettingInfo::Enum(StrId::STR_VCOM_TITLE, &CrossPointSettings::panelBlackDepth,
                                  {StrId::STR_VCOM_DEFAULT, StrId::STR_VCOM_LEVEL_FMT, StrId::STR_VCOM_LEVEL_FMT,
                                   StrId::STR_VCOM_LEVEL_FMT, StrId::STR_VCOM_LEVEL_FMT},
                                  "panelBlackDepthLevel", P::None)
                    .deviceOnly());
#endif
    // Night mode = inverted output polarity everywhere (ActivityManager
    // applies it to every activity).
    v.push_back(SettingInfo::Toggle(StrId::STR_NIGHT_MODE, &CrossPointSettings::screenInverted, "screenInverted", P::Display));
    v.push_back(SettingInfo::Enum(StrId::STR_REFRESH_FREQ, &CrossPointSettings::refreshFrequency,
                                  {StrId::STR_PAGES_1, StrId::STR_PAGES_5, StrId::STR_PAGES_10, StrId::STR_PAGES_15,
                                   StrId::STR_PAGES_30, StrId::STR_NEVER},
                                  "refreshFrequency", P::Display));
    // 0 off, 1 ripple.
    v.push_back(SettingInfo::Toggle(StrId::STR_PAGE_TURN_ANIM, &CrossPointSettings::pageTurnAnimation, "pageTurnAnimation",
                                    P::Display)
                    .withHint(StrId::STR_SET3_PAGE_ANIM_HINT));
#if FREEINK_CAP_FRONTLIGHT
    v.push_back(SettingInfo::Action(StrId::STR_SET3_LIGHT, P::Display, A::LightPanel));
    v.push_back(SettingInfo::Toggle(StrId::STR_RESTORE_LIGHT_ON_WAKE, &CrossPointSettings::frontlightRestoreOnWake,
                                    "frontlightRestoreOnWake", P::Display));
#endif
    // Grey text on ordinary screens (components/SystemTextAa.h); read at every frame, so a change applies at once.
    v.push_back(SettingInfo::Toggle(StrId::STR_SYSTEM_TEXT_AA, &CrossPointSettings::systemTextAa, "systemTextAa",
                                    P::Display)
                    .withHint(StrId::STR_SYSTEM_TEXT_AA_HINT)
                    .on(kInk4Board));
    // The reader's 目录 / 更多 cards over a frosted page; read whenever a card opens.
    v.push_back(SettingInfo::Toggle(StrId::STR_FROSTED_POPUPS, &CrossPointSettings::frostedPopups, "frostedPopups",
                                    P::Display)
                    .withHint(StrId::STR_FROSTED_POPUPS_HINT));
    // The control center: raised controls, and the page under its sheet frosted; read whenever it opens.
    v.push_back(SettingInfo::Toggle(StrId::STR_CC_RAISED, &CrossPointSettings::controlCenter3d, "controlCenter3d",
                                    P::Display)
                    .withHint(StrId::STR_CC_RAISED_HINT));
    v.push_back(SettingInfo::Toggle(StrId::STR_CC_FROST, &CrossPointSettings::controlCenterFrost,
                                    "controlCenterFrost", P::Display)
                    .withHint(StrId::STR_CC_FROST_HINT));
    // Fast black/white animation (components/DisplayAnim.h): read whenever a sheet opens or closes.
    v.push_back(SettingInfo::Toggle(StrId::STR_SYSTEM_ANIMATIONS, &CrossPointSettings::systemAnimations,
                                    "systemAnimations", P::Display)
                    .withHint(StrId::STR_SYSTEM_ANIMATIONS_HINT)
                    .on(kAnimBoard));

    // --- 显示与锁屏: 首页 ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET3_HOME, P::Home));
    v.push_back(SettingInfo::StaticEnum(StrId::STR_SET3_HOME_FOCUS, &CrossPointSettings::todayFocus, kTodayFocus,
                                        "todayFocus", P::Home));
    v.push_back(SettingInfo::StaticEnum(StrId::STR_SET3_HOME_LOWER, &CrossPointSettings::todayLower, kTodayLower,
                                        "todayLower", P::Home));

    // --- 显示与锁屏: 锁屏 ---
    // --- 显示与锁屏: 电池 (power/PowerSaver.h: applied on the main loop's next pass) ---
    v.push_back(SettingInfo::Heading(StrId::STR_POWER_SAVER_SECTION, P::Sleep));
    v.push_back(SettingInfo::Toggle(StrId::STR_POWER_SAVER, &CrossPointSettings::powerSaver, "powerSaver", P::Sleep)
                    .withHint(StrId::STR_POWER_SAVER_HINT));
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_LOCK, P::Sleep));
    v.push_back(SettingInfo::Action(StrId::STR_POSTER_APP_NAME, P::Sleep, A::Posters, StrId::STR_POSTER_SLEEP_LINK_HINT));
    v.push_back(SettingInfo::Enum(StrId::STR_SLEEP_SCREEN, &CrossPointSettings::sleepScreen, std::move(sleepScreenValues),
                                  "sleepScreen", P::Sleep));
    v.push_back(SettingInfo::Enum(StrId::STR_SLEEP_COVER_MODE, &CrossPointSettings::sleepScreenCoverMode,
                                  {StrId::STR_FIT, StrId::STR_CROP}, "sleepScreenCoverMode", P::Sleep));
    v.push_back(SettingInfo::Enum(StrId::STR_SLEEP_COVER_FILTER, &CrossPointSettings::sleepScreenCoverFilter,
                                  {StrId::STR_NONE_OPT, StrId::STR_FILTER_CONTRAST, StrId::STR_INVERTED},
                                  "sleepScreenCoverFilter", P::Sleep));
    v.push_back(SettingInfo::Toggle(StrId::STR_QUICK_RESUME_TIMEOUT, &CrossPointSettings::quickResumeSleepScreen,
                                    "quickResumeSleepScreen", P::Sleep));
    v.push_back(SettingInfo::Value(
                    StrId::STR_TIME_TO_SLEEP, &CrossPointSettings::sleepTimeoutMinutes,
                    {CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES, CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES, 1},
                    "sleepTimeoutMinutes", P::Sleep)
                    .withFormat(StrId::STR_SLEEP_TIMER_VALUE_FORMAT, StrId::STR_SLEEP_NEVER, 5));

    // --- 按键与手势: 手势 ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_GESTURES, P::Controls));
    v.push_back(SettingInfo::Toggle(StrId::STR_TOUCH_READER_CONTROLS, &CrossPointSettings::touchReaderControls,
                                    "touchReaderControls", P::Controls)
                    .on(kTouchBoard));
    v.push_back(SettingInfo::Enum(StrId::STR_NEXT_PAGE_GESTURE, &CrossPointSettings::pageTurnGesture,
                                  {StrId::STR_TAP_AND_SWIPE, StrId::STR_TAP_ONLY, StrId::STR_SWIPE_ONLY,
                                   StrId::STR_INVERTED_TAP, StrId::STR_DISABLED},
                                  "pageTurnGesture", P::Controls)
                    .on(kTouchBoard));
    v.push_back(SettingInfo::Enum(StrId::STR_PREV_PAGE_GESTURE, &CrossPointSettings::previousPageGesture,
                                  {StrId::STR_TAP_AND_SWIPE, StrId::STR_TAP_ONLY, StrId::STR_SWIPE_ONLY,
                                   StrId::STR_INVERTED_TAP, StrId::STR_DISABLED},
                                  "previousPageGesture", P::Controls)
                    .on(kTouchBoard));
    // The menu gesture choice only makes sense where the menu stays
    // reachable without the tap and the bottom edge is free (the capacitive
    // Home key); everywhere else the bottom-edge up-swipe is Home and the
    // center tap is the primary path. Persisted under the legacy
    // "tapForReaderMenu" key: old saves map 0 = Off, 1 = Tap.
    v.push_back(SettingInfo::Enum(StrId::STR_SHOW_READER_MENU, &CrossPointSettings::showReaderMenu,
                                  {StrId::STR_STATE_OFF, StrId::STR_STATE_TAP, StrId::STR_STATE_SWIPE_UP}, "tapForReaderMenu",
                                  P::Controls)
                    .on(kHomeKeyBoard));
    // Needs the QMI8658 IMU (X3).
    v.push_back(SettingInfo::Enum(StrId::STR_TILT_PAGE_TURN, &CrossPointSettings::tiltPageTurn,
                                  {StrId::STR_STATE_OFF, StrId::STR_NORMAL, StrId::STR_INVERTED}, "tiltPageTurn", P::Controls)
                    .on(kTiltBoard));

    // --- 按键与手势: 按键 ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_KEYS, P::Controls));
    v.push_back(SettingInfo::Enum(StrId::STR_SIDE_BTN_LAYOUT, &CrossPointSettings::sideButtonLayout,
                                  {StrId::STR_PREV_NEXT, StrId::STR_NEXT_PREV, StrId::STR_DISABLED, StrId::STR_NEXT_NEXT,
                                   StrId::STR_PREV_PREV},
                                  "sideButtonLayout", P::Controls));
    if (BoardConfig::isMetalioEInk4() || BoardConfig::isMetalioEInk4Plus()) {
      v.push_back(SettingInfo::Enum(StrId::STR_BACKGROUND_PLAYBACK_KEYS, &CrossPointSettings::backgroundPlaybackKeys,
                                    {StrId::STR_BACKGROUND_KEYS_PAGES, StrId::STR_BACKGROUND_KEYS_VOLUME},
                                    "backgroundPlaybackKeys", P::Controls));
    }
    v.push_back(SettingInfo::Enum(StrId::STR_LONG_PRESS_BEHAVIOR, &CrossPointSettings::longPressButtonBehavior,
                                  {StrId::STR_LONG_PRESS_BEHAVIOR_OFF, StrId::STR_LONG_PRESS_BEHAVIOR_SKIP,
                                   StrId::STR_LONG_PRESS_BEHAVIOR_ORIENTATION},
                                  "longPressButtonBehavior", P::Controls));
    // 快捷菜单: a row that opens its own page (ArcMenuSettingsActivity: 惯用手 + the
    // picture) and shows the current hand; arcMenuHand itself is persisted by the hidden entry (P::None). Values
    // from flash: an initializer list here is a small-data array in internal RAM in every translation unit that
    // builds this table (+4 B each).
    static constexpr StrId kHandValues[] = {StrId::STR_HAND_RIGHT, StrId::STR_HAND_LEFT};
    v.push_back(SettingInfo::Action(StrId::STR_ARC_MENU, P::Controls, SettingAction::ArcMenuHand));
    v.push_back(SettingInfo::StaticEnum(StrId::STR_ARC_HAND, &CrossPointSettings::arcMenuHand, kHandValues,
                                        "arcMenuHand", P::None));
    // Confirm's long press; the Home key's own long press (主页键) replaces it.
    v.push_back(SettingInfo::Enum(StrId::STR_LONG_PRESS_MENU, &CrossPointSettings::longPressMenuFunction,
                                  buildLongPressMenuValues(), "longPressAction", P::Controls)
                    .on(kNoHomeKeyBoard));
#if BOBO_BUTTON_UI
    // Button boards fix the power key (click = 团子, hold = sleep / off); keep key persisted only.
    v.push_back(SettingInfo::Enum(
                    StrId::STR_SHORT_PWR_BTN, &CrossPointSettings::shortPwrBtn,
                    {StrId::STR_IGNORE, StrId::STR_SLEEP, StrId::STR_PAGE_TURN, StrId::STR_FORCE_REFRESH, StrId::STR_FOOTNOTES},
                    "shortPwrBtn", P::None));
#elif FREEINK_CAP_TOUCH
    v.push_back(SettingInfo::Enum(StrId::STR_SHORT_PWR_BTN, &CrossPointSettings::shortPwrBtn,
                                  {StrId::STR_IGNORE, StrId::STR_SLEEP, StrId::STR_PAGE_TURN, StrId::STR_FORCE_REFRESH,
                                   StrId::STR_FOOTNOTES, StrId::STR_CONFIRM},
                                  "shortPwrBtn", P::Controls));
#else
    v.push_back(SettingInfo::Enum(
                    StrId::STR_SHORT_PWR_BTN, &CrossPointSettings::shortPwrBtn,
                    {StrId::STR_IGNORE, StrId::STR_SLEEP, StrId::STR_PAGE_TURN, StrId::STR_FORCE_REFRESH, StrId::STR_FOOTNOTES},
                    "shortPwrBtn", P::Controls));
#endif
    v.push_back(SettingInfo::Toggle(StrId::STR_FRONT_BTN_FOLLOW_ORIENTATION, &CrossPointSettings::frontButtonFollowOrientation,
                                    "frontButtonFollowOrientation", P::Controls)
                    .on(kButtonBoard));
    v.push_back(SettingInfo::Link(P::Controls, P::HomeKey, StrId::STR_SET3_HOME_KEY_HINT).on(kHomeKeyBoard));
    v.push_back(SettingInfo::Action(StrId::STR_REMAP_FRONT_BUTTONS, P::Controls, A::RemapFrontButtons).on(kButtonBoard));

    // --- 主页键 ---
    v.push_back(SettingInfo::StaticEnum(home_button::GESTURE_LABELS[0], home_button::FIELDS[0], home_button::ACTION_LABELS,
                                        home_button::KEYS[0], P::HomeKey)
                    .on(kHomeKeyBoard));
    v.push_back(SettingInfo::StaticEnum(home_button::GESTURE_LABELS[1], home_button::FIELDS[1], home_button::ACTION_LABELS,
                                        home_button::KEYS[1], P::HomeKey)
                    .on(kHomeKeyBoard));
    v.push_back(SettingInfo::StaticEnum(home_button::GESTURE_LABELS[2], home_button::FIELDS[2], home_button::ACTION_LABELS,
                                        home_button::KEYS[2], P::HomeKey)
                    .on(kHomeKeyBoard));

    // --- 阅读 ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET3_READING, P::Reading));
    v.push_back(SettingInfo::Action(StrId::STR_TEXT_SETTINGS, P::Reading, A::TextSettings));
    v.push_back(SettingInfo::Action(StrId::STR_MANAGE_FONTS, P::Reading, A::FontLibrary, StrId::STR_SET3_FONT_LIBRARY_HINT));
#if !(defined(BOBO_LITE) && BOBO_LITE)
    // API 8: which installed app opens each book format (BoBoLite has no installed apps).
    v.push_back(SettingInfo::Action(StrId::STR_ENGINE_SETTINGS, P::Reading, A::ReaderEngines, StrId::STR_ENGINE_SETTINGS_HINT));
#endif
    v.push_back(SettingInfo::Enum(
                    StrId::STR_ORIENTATION, &CrossPointSettings::orientation,
                    {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_ORIENTATION_INVERTED, StrId::STR_LANDSCAPE_CCW},
                    "orientation", P::Reading));
    v.push_back(SettingInfo::Enum(StrId::STR_IMAGES, &CrossPointSettings::imageRendering,
                                  {StrId::STR_IMAGES_DISPLAY, StrId::STR_IMAGES_PLACEHOLDER, StrId::STR_IMAGES_SUPPRESS},
                                  "imageRendering", P::Reading));
    v.push_back(SettingInfo::Link(P::Reading, P::StatusBar, StrId::STR_SET3_STATUS_BAR_HINT));
    // Page turning from inside a book (阅读设置 in the reader's 更多).
    v.push_back(SettingInfo::Link(P::Reading, P::Controls, StrId::STR_SET3_CONTROLS_HINT));

    // --- 文字与排版 (TextSettingsActivity) ---
    // Placeholders: getSettingsList() replaces both with the font registry's
    // families and the sizes the active family ships.
    v.push_back(SettingInfo::Enum(StrId::STR_FONT_FAMILY, nullptr, {}, "fontFamily", P::Text));
    v.push_back(SettingInfo::Enum(StrId::STR_FONT_SIZE, nullptr, {}, "fontSize", P::Text));
    v.push_back(SettingInfo::Enum(StrId::STR_LINE_SPACING, &CrossPointSettings::lineSpacing,
                                  {StrId::STR_TIGHT, StrId::STR_NORMAL, StrId::STR_WIDE, StrId::STR_EXTRA_WIDE}, "lineSpacing",
                                  P::Text));
    v.push_back(SettingInfo::Value(StrId::STR_WORD_SPACING, &CrossPointSettings::wordSpacing,
                                   {CrossPointSettings::WORD_SPACING_MIN, CrossPointSettings::WORD_SPACING_MAX,
                                    CrossPointSettings::WORD_SPACING_STEP},
                                   "wordSpacing", P::Text));
    v.push_back(SettingInfo::Enum(StrId::STR_CHARACTER_SPACING, &CrossPointSettings::characterSpacing,
                                  {StrId::STR_SPACING_MINUS_2, StrId::STR_SPACING_MINUS_1, StrId::STR_SPACING_ZERO,
                                   StrId::STR_SPACING_PLUS_1, StrId::STR_SPACING_PLUS_2},
                                  "characterSpacing", P::Text));
    v.push_back(SettingInfo::Value(StrId::STR_SCREEN_MARGIN, &CrossPointSettings::screenMargin,
                                   {CrossPointSettings::SCREEN_MARGIN_MIN, CrossPointSettings::SCREEN_MARGIN_MAX,
                                    CrossPointSettings::SCREEN_MARGIN_STEP},
                                   "screenMargin", P::Text));
    v.push_back(SettingInfo::Enum(StrId::STR_PARA_ALIGNMENT, &CrossPointSettings::paragraphAlignment,
                                  {StrId::STR_JUSTIFY, StrId::STR_ALIGN_LEFT, StrId::STR_CENTER, StrId::STR_ALIGN_RIGHT,
                                   StrId::STR_BOOK_S_STYLE},
                                  "paragraphAlignment", P::Text));
    v.push_back(SettingInfo::Toggle(StrId::STR_EMBEDDED_STYLE, &CrossPointSettings::embeddedStyle, "embeddedStyle", P::Text));
    v.push_back(SettingInfo::Toggle(StrId::STR_FOCUS_READING, &CrossPointSettings::focusReadingEnabled, "focusReadingEnabled",
                                    P::Text));
    // 段间距 in quarter lines (0..4); the legacy "extraParagraphSpacing" switch is migrated and written
    // by CrossPointSettings itself.
    v.push_back(SettingInfo::Value(StrId::STR_EXTRA_SPACING, &CrossPointSettings::paragraphSpacingLevel,
                                   {0, ReaderRenderSpec::PARAGRAPH_SPACING_MAX, 1}, "paragraphSpacingLevel", P::Text));
    v.push_back(SettingInfo::Value(StrId::STR_PARAGRAPH_INDENTATION, &CrossPointSettings::paragraphIndentSpaces, {0, 5, 1},
                                   "paragraphIndentSpaces", P::Text));
    v.push_back(SettingInfo::Toggle(StrId::STR_TEXT_AA, &CrossPointSettings::textAntiAliasing, "textAntiAliasing", P::Text));
    v.push_back(SettingInfo::Toggle(StrId::STR_TEXT_RULED_LINES, &CrossPointSettings::textRuledLines, "textRuledLines",
                                    P::Text));
    v.push_back(SettingInfo::Toggle(StrId::STR_PUBLISHER_FONTS, &CrossPointSettings::publisherFonts, "publisherFonts",
                                    P::Text));

    // --- 状态栏 ---
    v.push_back(SettingInfo::Toggle(StrId::STR_CHAPTER_PAGE_COUNT, &CrossPointSettings::statusBarChapterPageCount,
                                    "statusBarChapterPageCount", P::StatusBar));
    v.push_back(SettingInfo::Toggle(StrId::STR_BOOK_PROGRESS_PERCENTAGE, &CrossPointSettings::statusBarBookProgressPercentage,
                                    "statusBarBookProgressPercentage", P::StatusBar));
    v.push_back(SettingInfo::Enum(StrId::STR_PROGRESS_BAR, &CrossPointSettings::statusBarProgressBar,
                                  {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE}, "statusBarProgressBar", P::StatusBar));
    v.push_back(SettingInfo::Enum(StrId::STR_PROGRESS_BAR_THICKNESS, &CrossPointSettings::statusBarProgressBarThickness,
                                  {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM, StrId::STR_PROGRESS_BAR_THICK},
                                  "statusBarProgressBarThickness", P::StatusBar));
    v.push_back(SettingInfo::Enum(StrId::STR_TITLE, &CrossPointSettings::statusBarTitle,
                                  {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE}, "statusBarTitle", P::StatusBar));
    v.push_back(SettingInfo::Toggle(StrId::STR_BATTERY, &CrossPointSettings::statusBarBattery, "statusBarBattery",
                                    P::StatusBar));
    // Also the header's battery percentage outside the reader.
    v.push_back(SettingInfo::Enum(StrId::STR_HIDE_BATTERY, &CrossPointSettings::hideBatteryPercentage,
                                  {StrId::STR_NEVER, StrId::STR_IN_READER, StrId::STR_ALWAYS}, "hideBatteryPercentage",
                                  P::StatusBar));
    v.push_back(SettingInfo::Enum(StrId::STR_CLOCK, &CrossPointSettings::statusBarClock, std::move(statusBarClockValues),
                                  "statusBarClock", P::StatusBar)
                    .on(kClockBoard));

    // --- 阅读: 微信读书 ---
    v.push_back(SettingInfo::Heading(StrId::STR_CFG_WEREAD, P::WeRead));
    v.push_back(SettingInfo::Action(StrId::STR_HUB_SYNC, P::WeRead, A::WeReadSyncStatus, StrId::STR_HUB_SYNC_HINT));
    // On: positions sync at book open, chapter change, leaving the reader and lock (no timer).
    v.push_back(SettingInfo::Toggle(StrId::STR_CFG_SYNC_INTERVAL, &CrossPointSettings::wereadAutoSync, "wereadAutoSync",
                                    P::WeRead));
    v.push_back(SettingInfo::Enum(StrId::STR_WEREAD_SYNC_SCOPE, &CrossPointSettings::wereadSyncScope,
                                  {StrId::STR_WEREAD_SYNC_INTRO_COVER, StrId::STR_WEREAD_SYNC_ALL}, "wereadSyncScope",
                                  P::WeRead));
    // 阅读时长同步 is added by SettingsActivity: its consent never goes through the table.
    v.push_back(SettingInfo::Action(StrId::STR_WEREAD_ACCOUNT_TITLE, P::WeRead, A::WeReadAccount,
                                    StrId::STR_WEREAD_ACCOUNT_SUB));

    // --- BoBo阅读: its 设置 tab draws these (BoBoReadActivity) ---
    v.push_back(SettingInfo::Enum(StrId::STR_BOBOREAD_SCOPE, &CrossPointSettings::boboReadScope,
                                  {StrId::STR_BOBOREAD_SCOPE_CARD, StrId::STR_BOBOREAD_SCOPE_FOLDER}, "boboReadScope",
                                  P::BoBoRead));
    v.push_back(SettingInfo::String(StrId::STR_BOBOREAD_SCOPE_FOLDER_PATH, SETTINGS.boboReadFolder,
                                    sizeof(SETTINGS.boboReadFolder), "boboReadFolder", P::BoBoRead));
    v.push_back(SettingInfo::Toggle(StrId::STR_BOBOREAD_AUTO_SCAN, &CrossPointSettings::boboReadAutoScan, "boboReadAutoScan",
                                    P::BoBoRead)
                    .withHint(StrId::STR_BOBOREAD_AUTO_SCAN_HINT));
    v.push_back(SettingInfo::Toggle(StrId::STR_BOBOREAD_SHOW_HIDDEN, &CrossPointSettings::boboReadShowHidden,
                                    "boboReadShowHidden", P::BoBoRead)
                    .withHint(StrId::STR_BOBOREAD_SHOW_HIDDEN_HINT));
    v.push_back(SettingInfo::Enum(StrId::STR_BOBOREAD_DEFAULT_SORT, &CrossPointSettings::boboReadSort,
                                  {StrId::STR_BOBOREAD_SORT_RECENT, StrId::STR_BOBOREAD_SORT_TITLE, StrId::STR_BOBOREAD_AUTHOR,
                                   StrId::STR_BOBOREAD_SORT_ADDED},
                                  "boboReadSort", P::BoBoRead));
    v.push_back(SettingInfo::Enum(StrId::STR_BOBOREAD_VIEW, &CrossPointSettings::boboReadView,
                                  {StrId::STR_BOBOREAD_VIEW_GRID, StrId::STR_BOBOREAD_VIEW_LIST}, "boboReadLayout3", P::BoBoRead));

    // --- 声音与触感 ---
    if (voice::VoiceAudio::supported()) {
      v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_SOUND, P::SoundAi));
    }
    // Voice chat volume; the control center and the voice sheet set it too.
    v.push_back(SettingInfo::Value(StrId::STR_SPEAKER_VOLUME, &CrossPointSettings::speakerVolume, {0, 100, 5}, "speakerVolume",
                                   voice::VoiceAudio::supported() ? P::SoundAi : P::None)
                    .withFormat(StrId::STR_SET3_PERCENT_FMT, StrId::STR_NONE_OPT, 20));
#if FREEINK_CAP_HAPTIC
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_HAPTICS, P::SoundAi));
    v.push_back(SettingInfo::Enum(StrId::STR_VIBRATION, &CrossPointSettings::vibration,
                                  {StrId::STR_VIBRATION_TOUCH, StrId::STR_VIBRATION_TOUCH_PAGE, StrId::STR_STATE_OFF},
                                  "vibration", P::SoundAi));
    v.push_back(SettingInfo::Enum(StrId::STR_HAPTIC_INTENSITY, &CrossPointSettings::hapticIntensity,
                                  {StrId::STR_HAPTIC_LOW, StrId::STR_HAPTIC_MEDIUM, StrId::STR_HAPTIC_HIGH}, "hapticIntensity",
                                  P::SoundAi));
#endif

    // --- 声音与蓝牙: BluetoothSettingsActivity draws them with the headsets ---
    v.push_back(SettingInfo::Toggle(StrId::STR_BT_AUTO_CONNECT, &CrossPointSettings::btAutoConnect, "btAutoConnect",
                                    P::Bluetooth)
                    .withHint(StrId::STR_BT_AUTO_CONNECT_HINT));
    v.push_back(SettingInfo::Toggle(StrId::STR_BT_AI_MIC, &CrossPointSettings::btAiHeadsetMic, "btAiHeadsetMic", P::Bluetooth)
                    .withHint(StrId::STR_BT_AI_MIC_HINT));
    // The headset's own volume; the control center's volume bar sets it while one is connected.
    v.push_back(SettingInfo::Value(StrId::STR_SPEAKER_VOLUME, &CrossPointSettings::headsetVolume, {0, 100, 5}, "headsetVolume",
                                   P::None));

    // --- 语言与时间 ---
    v.push_back(SettingInfo::Action(StrId::STR_LANGUAGE, P::TimeLanguage, A::Language));
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_TIME, P::TimeLanguage));
    v.push_back(SettingInfo::Action(StrId::STR_TIMEZONE, P::TimeLanguage, A::Timezone).on(kClockBoard));
    // Auto follows the zone's DST rule; On/Off override it.
    v.push_back(SettingInfo::Enum(StrId::STR_CLOCK_DST, &CrossPointSettings::clockDst,
                                  {StrId::STR_CLOCK_DST_AUTO, StrId::STR_STATE_ON, StrId::STR_STATE_OFF}, "clockDst",
                                  P::TimeLanguage)
                    .on(kClockBoard));
    v.push_back(SettingInfo::Enum(StrId::STR_CLOCK_FORMAT, &CrossPointSettings::clockFormat,
                                  {StrId::STR_CLOCK_FORMAT_24H, StrId::STR_CLOCK_FORMAT_12H}, "clockFormat", P::TimeLanguage)
                    .on(kClockBoard));
    v.push_back(SettingInfo::Toggle(StrId::STR_SET3_HEADER_CLOCK, &CrossPointSettings::clockShowInHeader, "clockShowHeader",
                                    P::TimeLanguage)
                    .on(kClockBoard));
    v.push_back(SettingInfo::Action(StrId::STR_CLOCK_SYNC_NOW, P::TimeLanguage, A::ClockSync).on(kClockBoard));

    // --- 系统 ---
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_UPDATES, P::System));
    v.push_back(SettingInfo::Action(StrId::STR_CHECK_UPDATES, P::System, A::CheckForUpdates));
    // Pop up a "new version" prompt when the background check-in reports one.
    v.push_back(SettingInfo::Toggle(StrId::STR_OTA_AUTO_CHECK, &CrossPointSettings::autoCheckUpdates, "autoCheckUpdates",
                                    P::System));
    // Listed only while a build is skipped (SETTINGS.skippedUpdateBuild).
    v.push_back(SettingInfo::Action(StrId::STR_SET3_UNSKIP, P::System, A::ClearSkippedUpdate));
    v.push_back(SettingInfo::Action(StrId::STR_SD_FIRMWARE_UPDATE, P::System, A::SdFirmwareUpdate));
    v.push_back(SettingInfo::Heading(StrId::STR_SET4_SEC_THIS_DEVICE, P::System));
    v.push_back(SettingInfo::Action(StrId::STR_HUB_CACHE, P::System, A::BooksAndCache, StrId::STR_HUB_CACHE_HINT));
    v.push_back(SettingInfo::Action(StrId::STR_SET4_ONBOARDING, P::System, A::Onboarding));
    v.push_back(SettingInfo::Action(StrId::STR_SUPPORT_TITLE, P::System, A::Support));
    // USB app development (app-sdk/tools/bobo.py): consent on the device itself, never from the web page.
    v.push_back(SettingInfo::Toggle(StrId::STR_DEV_MODE, &CrossPointSettings::developerMode, "developerMode", P::System)
                    .withHint(StrId::STR_DEV_MODE_HINT)
                    .deviceOnly());
    v.push_back(SettingInfo::Action(StrId::STR_ABOUT, P::System, A::About));
    v.push_back(SettingInfo::Action(StrId::STR_SET3_RESET, P::System, A::ResetDefaults, StrId::STR_SET3_RESET_HINT));
    v.push_back(SettingInfo::Action(StrId::STR_FACTORY_RESET, P::System, A::FactoryReset, StrId::STR_FACTORY_RESET_HINT));
    v.push_back(SettingInfo::Action(StrId::STR_FORMAT_SD, P::System, A::FormatSd, StrId::STR_FORMAT_SD_HINT));

    // --- 灯光: the control center's light panel owns these; on the web page ---
#if FREEINK_CAP_FRONTLIGHT
    v.push_back(SettingInfo::Value(StrId::STR_BRIGHTNESS, &CrossPointSettings::frontlightBrightness, {0, 100, 5},
                                   "frontlightBrightness", P::Light)
                    .keptOnReset());
#if FREEINK_CAP_WARMLIGHT
    v.push_back(SettingInfo::Value(StrId::STR_WARMTH, &CrossPointSettings::frontlightWarmth, {0, 100, 5}, "frontlightWarmth",
                                   P::Light)
                    .keptOnReset());
#endif
    v.push_back(SettingInfo::Toggle(StrId::STR_FRONTLIGHT, &CrossPointSettings::frontlightOn, "frontlightOn", P::Light)
                    .keptOnReset());
#else
    v.push_back(SettingInfo::Value(StrId::STR_BRIGHTNESS, &CrossPointSettings::frontlightBrightness, {0, 100, 5},
                                   "frontlightBrightness", P::None));
    v.push_back(SettingInfo::Toggle(StrId::STR_FRONTLIGHT, &CrossPointSettings::frontlightOn, "frontlightOn", P::None));
#endif

    // --- Persisted only ---
    // LEGACY: retired quarter-hour UTC offset (biased by 48). Persisted so
    // timezones::activeIndex() can migrate it into clockTimezone.
    v.push_back(SettingInfo::Value(StrId::STR_CLOCK, &CrossPointSettings::clockUtcOffsetQ, {0, 104, 1}, "clockUtcOffsetQ",
                                   P::None));
    // Index into the append-only table in src/util/Timezones.cpp; 255 = unset.
    // The 时区 row (TimezonePickerActivity) edits it.
    v.push_back(SettingInfo::Value(StrId::STR_TIMEZONE, &CrossPointSettings::clockTimezone, {0, 255, 1}, "clockTimezone",
                                   P::None));
    // Set by the picker: tells an explicit UTC from a 2.4.x leftover (timezones::activeIndex()).
    v.push_back(SettingInfo::Toggle(StrId::STR_TIMEZONE, &CrossPointSettings::clockTimezoneChosen, "clockTimezoneChosen",
                                    P::None));
    // NTP debounce flag; 立即同步时钟 re-syncs.
    v.push_back(SettingInfo::Toggle(StrId::STR_CLOCK_SYNCED, &CrossPointSettings::clockHasBeenSynced, "clockHasBeenSynced",
                                    P::None));
    // --- BoBo阅读 2.5.5 (Books layout): 主页's goals (its 设置 page draws them; a card on the web page) ---
    v.push_back(SettingInfo::Value(StrId::STR_BOBOREAD_DAILY_GOAL, &CrossPointSettings::readingGoalMinutes, {5, 120, 5},
                                   "readingGoalMinutes", P::BoBoRead));
    v.push_back(SettingInfo::Value(StrId::STR_BOBOREAD_YEARLY_GOAL, &CrossPointSettings::yearlyBookGoal, {1, 100, 1},
                                   "yearlyBookGoal", P::BoBoRead));
    // 书库's 新 tag: the first firstSeen that counts as new (lo / hi byte; 0xFFFF unset). Persisted only.
    v.push_back(SettingInfo::Value(StrId::STR_BOBOREAD_NEW, &CrossPointSettings::boboReadNewLo, {0, 255, 1},
                                   "boboReadNewLo", P::None));
    v.push_back(SettingInfo::Value(StrId::STR_BOBOREAD_NEW, &CrossPointSettings::boboReadNewHi, {0, 255, 1},
                                   "boboReadNewHi", P::None));
    // --- Reader 2.5.5 Books chrome: 主题与设置's theme and its switches (the reader edits them) ---
    v.push_back(SettingInfo::Value(StrId::STR_READER_THEME_SETTINGS, &CrossPointSettings::readerTheme, {0, 5, 1},
                                   "readerTheme", P::None));
    v.push_back(SettingInfo::Toggle(StrId::STR_CT_TITLE, &CrossPointSettings::readerThemeEdited, "readerThemeEdited",
                                    P::None));
    v.push_back(SettingInfo::Toggle(StrId::STR_CT_BOLD_TEXT, &CrossPointSettings::readerBoldText, "readerBoldText",
                                    P::None));
    v.push_back(SettingInfo::Toggle(StrId::STR_THEME_QUIET, &CrossPointSettings::readerFocusChrome, "readerFocusChrome",
                                    P::None));
    return v;
  }();
}

#if defined(BOBO_LITE) && BOBO_LITE
// BoBoLite (no PSRAM): no resident copy. It held ~19 KB of internal RAM for good (measured on the
// E39P1); getSettingsList() and settingsForPage() return copies anyway, so building it per call
// costs a call no more at its peak than before.
inline std::vector<SettingInfo> settingsTable() { return buildSettingsTable(); }
#else
inline const std::vector<SettingInfo>& settingsTable() {
  static const std::vector<SettingInfo> table = buildSettingsTable();
  return table;
}
#endif

// Whether this board has the hardware the entry needs. Entries it lacks are
// neither shown nor persisted.
inline bool settingOnBoard(const SettingInfo& s) {
  if ((s.board & kTouchBoard) && !bobo::input::boardHasTouch()) return false;
  if ((s.board & kButtonBoard) && bobo::input::boardHasTouch()) return false;
  if ((s.board & kHomeKeyBoard) && !bobo::input::boardHasHomeKey()) return false;
  if ((s.board & kTiltBoard) && !halTiltSensor.isAvailable()) return false;
  return true;
}

// Whether a persisted entry is shown (device page and web page).
inline bool settingShown(const SettingInfo& s) {
  if (s.page == SettingPage::None) return false;
  // Device rows and both sides of the web settings API, not settings.json persistence.
  if (s.page == SettingPage::WeRead && !weread::installed()) return false;
  if ((s.board & kClockBoard) && !halClock.isAvailable()) return false;
  if ((s.board & kNoHomeKeyBoard) && bobo::input::boardHasHomeKey()) return false;
  if ((s.board & kCellBoard) && !cellular::present()) return false;
  if ((s.board & kInk4Board) && !display.supportsInk4()) return false;
  if ((s.board & kAnimBoard) && !displayanim::supported()) return false;
  return true;
}

// This board's settings, for settings.json and the web page. When an
// SdCardFontRegistry is supplied the font-family entry lists its families; the
// font-size entry is always rebuilt, since its options are the point sizes of
// the active family rather than a fixed enum.
inline std::vector<SettingInfo> getSettingsList(const SdCardFontRegistry* registry = nullptr) {
  const auto& table = settingsTable();
  std::vector<SettingInfo> v;
  v.reserve(table.size());
  for (const auto& s : table) {
    if (!settingOnBoard(s)) continue;
    if (s.nameId == StrId::STR_FONT_FAMILY && s.page == SettingPage::Text) {
      v.push_back(buildFontFamilySetting(registry));
    } else if (s.nameId == StrId::STR_FONT_SIZE && s.page == SettingPage::Text) {
      v.push_back(buildFontSizeSetting(registry));
    } else {
      v.push_back(s);
    }
  }
  return v;
}

// The rows of one device page, in table order.
inline std::vector<SettingInfo> settingsForPage(const SettingPage page) {
  const auto& table = settingsTable();
  const auto wanted = [page](const SettingInfo& s) { return s.page == page && settingOnBoard(s) && settingShown(s); };
  std::vector<SettingInfo> v;
  v.reserve(static_cast<size_t>(std::count_if(table.begin(), table.end(), wanted)) + 1);
  for (const auto& s : table) {
    if (wanted(s)) v.push_back(s);
  }
  return v;
}
