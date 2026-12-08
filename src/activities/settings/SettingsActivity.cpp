#include "SettingsActivity.h"
#include "apps/WeReadInstall.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "AboutActivity.h"
#include "BoBoAccountActivity.h"
#include "ButtonRemapActivity.h"
#include "ClockSyncActivity.h"
#include "CrossPointSettings.h"
#include "FontDownloadActivity.h"
#include "LanguageSelectActivity.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "OtaUpdateActivity.h"
#include "PanelVcomActivity.h"
#include "SdCardFontSystem.h"
#include "SdFirmwareUpdateActivity.h"
#include "SettingsList.h"
#include "SupportActivity.h"
#include "TextSettingsActivity.h"
#include "ArcMenuSettingsActivity.h"
#include "ReaderEnginesActivity.h"
#include "TimezonePickerActivity.h"
#include "activities/ai/AiAbilitiesActivity.h"
#include "activities/ai/AiSettingsActivity.h"
#include "activities/apps/HuabaoActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/onboarding/Onboarding.h"
#include "activities/util/FrontlightPanelActivity.h"
#include "activities/util/IntervalSelectionActivity.h"
#include "activities/weread/WeReadAccountActivity.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadReadingTimeConsentActivity.h"
#include "activities/weread/WeReadReadingTimePolicy.h"
#include "activities/weread/WeReadStorageActivity.h"
#include "activities/weread/WeReadSyncStatusActivity.h"
#include "activities/weread/WeReadTextActivity.h"
#include "ai/VoiceAssistant.h"
#include "ai/VoiceAudio.h"
#include "audio/BluetoothAudio.h"
#include "BluetoothSettingsActivity.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "network/Cellular.h"
#include "util/FactoryReset.h"
#include "util/Timezones.h"

namespace fui = freeink::ui;

// A default-initialised CrossPointSettings for 恢复默认设置. Its constructor is
// private; CrossPointSettings befriends this.
struct SettingsDefaults {
  static std::unique_ptr<CrossPointSettings> make() {
    // Not makeUniqueNoThrow: only this friend may call the constructor.
    return std::unique_ptr<CrossPointSettings>(new (std::nothrow) CrossPointSettings());
  }
};

namespace {
namespace chrome = ui::chrome;

// The 状态栏 page's live preview, pinned above the button hints.
constexpr int kPreviewTextPadding = ui::pickPx(40, 50);

// Section cards: 48 px rows on a
// hairline card, their text this far in from the card's edge; the section's
// letter-spaced label above its card; cards this far apart.
constexpr int kRowH = ui::pickPx(48, 60);
constexpr int kRowPadY = ui::pickPx(8, 10);
constexpr int kTextInset = ui::pickPx(16, 20);
constexpr int kLabelGap = ui::pickPx(5, 6);
constexpr int kSectionGap = ui::pickPx(10, 12);
// A value gets at most this share of the row, so the title keeps its room.
constexpr int kValuePercent = 55;
// Button cursor: a bar in the left margin, as on 我的.
constexpr int kBarInset = ui::pickPx(10, 12);
constexpr int kBarW = ui::pickPx(3, 4);
constexpr int kBarH = ui::pickPx(26, 32);

int statusBarPreviewBand() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  return UITheme::getInstance().getStatusBarHeight() + kPreviewTextPadding + metrics.verticalSpacing;
}

bool updateOffered(const bobocloud::Status& st) {
  return st.updateAvailable && st.updateBuild > bobocloud::firmwareBuild();
}

// "方正中雅宋简 · 18 pt": the reader font, by its display name.
std::string textSummary() {
  const char* family = SETTINGS.sdFontFamilyName;
  for (const auto& f : sdFontSystem.registry().getFamilies()) {
    if (f.name == SETTINGS.sdFontFamilyName) {
      family = f.label();
      break;
    }
  }
  char line[96];
  snprintf(line, sizeof(line), tr(STR_SET3_TEXT_FMT), family, static_cast<unsigned>(SETTINGS.fontPointSize));
  return line;
}

// The current value of an ENUM or VALUE row.
std::string valueText(const SettingInfo& s) {
  if (s.type == SettingType::ENUM) {
    const uint8_t value = s.valuePtr ? SETTINGS.*(s.valuePtr) : s.valueGetter ? s.valueGetter() : 0;
    // A corrupt/migrated settings byte must not index past the table.
    if (!s.enumStringValues.empty()) return value < s.enumStringValues.size() ? s.enumStringValues[value] : "";
    const auto labels = s.enumLabels();
    return value < labels.size() ? I18N.get(labels[value]) : "";
  }
  if (s.type == SettingType::VALUE && s.valuePtr) {
    const unsigned value = SETTINGS.*(s.valuePtr);
    if (s.maxLabelId != StrId::STR_NONE_OPT && value >= s.valueRange.max) return I18N.get(s.maxLabelId);
    if (s.valueFormatId == StrId::STR_NONE_OPT) return std::to_string(value);
    char line[32];
    snprintf(line, sizeof(line), I18N.get(s.valueFormatId), value);
    return line;
  }
  return "";
}
}  // namespace

std::string settingsWifiStatus() {
  if (bobo::net::wifi::connected()) {
    char line[80];
    snprintf(line, sizeof(line), tr(STR_SET3_WIFI_CONNECTED_FMT), bobo::net::wifi::ssid().c_str());
    return line;
  }
  if (cellular::selected()) return tr(STR_WIFI_OFF_FOR_4G);  // 4G carries the network; Wi-Fi stays off
  if (bobo::net::autoReconnectPaused()) return tr(STR_SET3_WIFI_PAUSED);
  if (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_OFFLINE) return tr(STR_SET3_WIFI_OFFLINE);
  return tr(STR_NET_ON_DEMAND);  // online mode: the radio comes up whenever something needs it
}

namespace {
// 设置 › 网络 › 4G 状态 (and the root row while 4G carries the network).
std::string cellStatusText() {
  if (!cellular::selected()) return tr(STR_CELL_STATE_OFF);
  const auto st = cellular::status();
  if (st.probing) return tr(STR_CELL_REGISTERING);
  char line[64];
  switch (st.state) {
    case cellular::State::Online:
      snprintf(line, sizeof(line), tr(STR_CELL_STATE_ONLINE_FMT), static_cast<int>(st.bars));
      return line;
    case cellular::State::NoSim:
      return tr(STR_CELL_NO_SIM);
    case cellular::State::NoService:
      return tr(STR_CELL_NO_SIGNAL);
    case cellular::State::NoModule:
      return tr(STR_CELL_NO_MODULE);
    case cellular::State::Failed:
      return tr(STR_CELL_NO_SERVICE);
    case cellular::State::Off:
    case cellular::State::Starting:
    case cellular::State::Registering:
    default:
      return tr(STR_CELL_REGISTERING);
  }
}

// The SIM row: the choice, and the card auto settled on.
std::string cellSimText() {
  const cellular::Sim sim = cellular::activeSim();
  switch (SETTINGS.cellSimSlot) {
    case CrossPointSettings::CELL_SIM_TRAY:
      return tr(STR_CELL_SIM_TRAY);
    case CrossPointSettings::CELL_SIM_BUILTIN:
      return tr(STR_CELL_SIM_BUILTIN);
    default:
      break;
  }
  if (sim == cellular::Sim::Unknown) return tr(STR_CELL_SIM_AUTO);
  char line[48];
  snprintf(line, sizeof(line), tr(STR_CELL_SIM_AUTO_FMT),
           I18N.get(sim == cellular::Sim::Tray ? StrId::STR_CELL_SIM_TRAY : StrId::STR_CELL_SIM_BUILTIN));
  return line;
}

// What the 4G rows show, packed: a change redraws the network page.
uint32_t cellSignature() {
  const auto st = cellular::status();
  return static_cast<uint32_t>(st.state) | static_cast<uint32_t>(st.bars) << 8 |
         static_cast<uint32_t>(st.probing) << 12 | static_cast<uint32_t>(cellular::activeSim()) << 16 |
         static_cast<uint32_t>(cellular::selected()) << 20;
}
}  // namespace

std::string settingsAiService() {
  const auto route = static_cast<voice::Route>(SETTINGS.aiVoiceRoute);
  if (route == voice::Route::Off) return tr(STR_AI_SERVICE_OFF);
  if (route == voice::Route::Xiaozhi) return tr(STR_AI_ROUTE_XIAOZHI);
  return SETTINGS.aiServiceName[0] ? SETTINGS.aiServiceName : tr(STR_AI_ROUTE_STEPFUN);
}

std::vector<SettingPage> settingScreenPages(const SettingPage page) {
  if (page == SettingPage::WeRead && !weread::installed()) return {};
  switch (page) {
    case SettingPage::Display:
      return {SettingPage::Display, SettingPage::Home, SettingPage::Sleep};
    case SettingPage::Reading:
      if (!weread::installed()) return {SettingPage::Reading};
      return {SettingPage::Reading, SettingPage::WeRead};
    default:
      return {page};
  }
}

SettingsActivity::SettingsActivity(GfxRenderer& renderer, MappedInputManager& input, const SettingPage page)
    : UiListActivity("Settings", renderer, input), page_(page) {}

void SettingsActivity::onEnter() {
  preserveQuickResumeTimeoutOn =
      SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
  quickResumeTimeoutAutoEnabled = false;
  syncQuickResumeTimeoutForSleepScreen(true, false);
  if (page_ == SettingPage::Reading) sdFontSystem.refreshIfDirty();
  rebuildSettingsLists();
  UiListActivity::onEnter();
}

void SettingsActivity::onExit() {
  optionPopup.dismiss();
  Activity::onExit();
}

// The rows of the screen's pages; a section's label goes with its first row.
void SettingsActivity::rebuildSettingsLists() {
  settings_.clear();
  rowSections_.clear();
  for (const SettingPage page : settingScreenPages(page_)) {
    std::vector<SettingInfo> rows = settingsForPage(page);
    // The skipped build is only worth a row while there is one.
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [](const SettingInfo& s) {
                                return s.action == SettingAction::ClearSkippedUpdate &&
                                       SETTINGS.skippedUpdateBuild == 0;
                              }),
               rows.end());
    appendPageRows(page, rows);
    // A heading labels the next row; one without rows after it (all left out
    // on this board) gives way to the next.
    StrId label = StrId::STR_NONE_OPT;
    for (SettingInfo& s : rows) {
      if (s.heading) {
        label = s.nameId;
        continue;
      }
      rowSections_.push_back(label);
      label = StrId::STR_NONE_OPT;
      settings_.push_back(std::move(s));
    }
  }
  // A screen of one card needs no label: the header names it.
  if (std::none_of(rowSections_.begin() + (rowSections_.empty() ? 0 : 1), rowSections_.end(),
                   [](const StrId label) { return label != StrId::STR_NONE_OPT; }))
    std::fill(rowSections_.begin(), rowSections_.end(), StrId::STR_NONE_OPT);
  // AI 能力's value; the app registry belongs to this task, not to render().
  if (page_ == SettingPage::Root) aiAbilities_ = aiabilities::summary(aiabilities::apps());
  settingsCount = static_cast<int>(settings_.size());
  rebuildRowItems();
  if (nav.selected.load() >= settingsCount) nav.selected = std::max(0, settingsCount - 1);
}

// Rows that are not in the table.
void SettingsActivity::appendPageRows(const SettingPage page, std::vector<SettingInfo>& rows) {
  switch (page) {
    case SettingPage::WeRead: {
      // No generic setter: enabling always goes through the local risk dialog.
      auto row = SettingInfo::DynamicEnum(
          StrId::STR_CFG_TIME_SYNC, {StrId::STR_STATE_OFF, StrId::STR_STATE_ON},
          [] { return static_cast<uint8_t>(SETTINGS.wereadReadingTimeSync.load()); }, nullptr);
      // Above the account row.
      const auto account = std::find_if(rows.begin(), rows.end(), [](const SettingInfo& s) {
        return s.action == SettingAction::WeReadAccount;
      });
      rows.insert(account, std::move(row));
      break;
    }
    default:
      break;
  }
}

// Labels, section headings and action values; structural, so only on a page
// (re)build. The switches and values are refreshed in buildScreen().
void SettingsActivity::rebuildRowItems() {
  rowValues_.assign(settings_.size(), std::string());
  rowItems_.clear();
  rowItems_.reserve(settings_.size());
  for (size_t i = 0; i < settings_.size(); i++) {
    fui::ListItem item;
    item.label = I18N.get(settings_[i].nameId);
    // The heading's room above the row; drawSections() draws the label itself,
    // letter-spaced.
    if (rowSections_[i] != StrId::STR_NONE_OPT) item.sectionHeading = " ";
    item.actionValue = static_cast<int16_t>(i);
    rowItems_.push_back(item);
  }
}

bool SettingsActivity::isSwitch(const SettingInfo& setting) {
  if (setting.type == SettingType::TOGGLE) return true;
  if (setting.type != SettingType::ENUM || !setting.enumStringValues.empty()) return false;
  const auto labels = setting.enumLabels();
  return labels.size() == 2 && labels[0] == StrId::STR_STATE_OFF && labels[1] == StrId::STR_STATE_ON;
}

// What the row shows at its right: the current value, or the state of what it
// opens (nothing for a page of many things).
std::string SettingsActivity::rowValue(const SettingInfo& s) const {
  char line[96];
  switch (s.action) {
    case SettingAction::OpenPage:
      switch (s.target) {
        case SettingPage::Network:
          // The network's name (or 4G's state); the WLAN page says more.
          if (cellular::selected())
            return cellular::online() ? std::string(tr(STR_CELL_KEY))
                                      : std::string(tr(STR_CELL_KEY)) + " · " + cellStatusText();
          return bobo::net::wifi::connected() ? std::string(bobo::net::wifi::ssid().c_str()) : tr(STR_SET4_NOT_CONNECTED);
        case SettingPage::SoundAi:
          snprintf(line, sizeof(line), tr(STR_SET4_VOLUME_FMT), static_cast<unsigned>(SETTINGS.speakerVolume));
          return line;
        case SettingPage::Reading:
          return textSummary();
        case SettingPage::TimeLanguage:
          return I18N.getLanguageName(I18N.getLanguage());
        case SettingPage::System: {
          const auto st = bobocloud::status();
          if (!updateOffered(st)) return bobocloud::firmwareVersion();
          snprintf(line, sizeof(line), tr(STR_SET3_UPDATE_AVAILABLE_FMT), st.updateVersion.c_str());
          return line;
        }
        default:
          return "";
      }
    case SettingAction::Network:
      return settingsWifiStatus();
    case SettingAction::BoBoAccount: {
      const auto st = bobocloud::status();
      if (!st.bound) return tr(STR_SET4_SIGNED_OUT);
      return st.ownerName.empty() ? std::string(tr(STR_SET3_BOUND)) : st.ownerName;
    }
    case SettingAction::Bluetooth:
      return bt::headsetConnected() ? std::string(bt::headsetName()) : tr(STR_SET4_NOT_CONNECTED);
    case SettingAction::AiAssistant:
      return settingsAiService();
    case SettingAction::AiAbilities:
      return aiAbilities_;
    case SettingAction::CellStatus:
      return cellStatusText();
    case SettingAction::LightPanel:
      if (!Frontlight.isOn()) return tr(STR_STATE_OFF);
      snprintf(line, sizeof(line), tr(STR_SET3_LIGHT_FMT), static_cast<unsigned>(Frontlight.brightness()));
      return line;
    case SettingAction::TextSettings:
      return textSummary();
    case SettingAction::Language:
      return I18N.getLanguageName(I18N.getLanguage());
    case SettingAction::ArcMenuHand:
      return SETTINGS.arcMenuHand ? tr(STR_HAND_LEFT) : tr(STR_HAND_RIGHT);
    case SettingAction::Timezone:
      return timezones::table()[timezones::activeIndex()].name;
    case SettingAction::ClockSync: {
      // The current time itself: it confirms the sync and previews format/zone.
      char time[16];
      if (SETTINGS.clockHasBeenSynced && halClock.formatTime(time, sizeof(time), SETTINGS.clockFormat == 1))
        return time;
      return tr(STR_NOT_SET);
    }
    case SettingAction::CheckForUpdates: {
      const auto st = bobocloud::status();
      if (updateOffered(st))
        snprintf(line, sizeof(line), tr(STR_SET3_UPDATE_AVAILABLE_FMT), st.updateVersion.c_str());
      else
        snprintf(line, sizeof(line), tr(STR_SET3_CURRENT_VERSION_FMT), bobocloud::firmwareVersion(),
                 bobocloud::firmwareBuild());
      return line;
    }
    case SettingAction::ClearSkippedUpdate: {
      // The version name is known while the cloud still offers that build.
      const auto st = bobocloud::status();
      const unsigned build = SETTINGS.skippedUpdateBuild;
      char version[48];
      if (static_cast<unsigned>(st.updateBuild) == build && !st.updateVersion.empty())
        snprintf(version, sizeof(version), "%s (%u)", st.updateVersion.c_str(), build);
      else
        snprintf(version, sizeof(version), "%u", build);
      snprintf(line, sizeof(line), tr(STR_SET3_SKIPPED_FMT), version);
      return line;
    }
    default:
      break;
  }
  if (s.valuePtr == &CrossPointSettings::cellSimSlot) return cellSimText();
  if (s.type == SettingType::ENUM || s.type == SettingType::VALUE) return valueText(s);
  return "";
}

void SettingsActivity::activateIndex(const int index) {
  if (optionPopup.isActive() || index < 0 || index >= settingsCount) return;
  app.clearTapFlash();
  nav.selected = index;
  toggleCurrentSetting();
  requestUpdate();
}

void SettingsActivity::onBackButton() { finish(); }

void SettingsActivity::applySettingChange(uint8_t CrossPointSettings::* valuePtr) {
  if (valuePtr == &CrossPointSettings::wereadNetworkMode) {
    if (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE) {
      bobo::net::request();
    } else {
      if (weread::installed()) WeReadBackground::instance().cancelNetwork();
      bobo::net::shutdown(renderer);
    }
  } else if (valuePtr == &CrossPointSettings::clockDst) {
    timezones::applyToClock();
  } else if (valuePtr == &CrossPointSettings::netTransport) {
    // As the control center's network key: 4G needs online mode; the network restarts on the
    // new carrier (4G registers at once, it takes a while).
    if (SETTINGS.netTransport == 1) {
      SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
      SETTINGS.saveToFile();
      if (!cellular::known()) cellular::probe();
    }
    if (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE) {
      bobo::net::shutdown(renderer);
      bobo::net::request();
    }
  } else if (valuePtr == &CrossPointSettings::cellSimSlot) {
    cellular::retry();
  }
}

// The 4G rows follow the link (registering, no SIM, signal) while the network page is open.
void SettingsActivity::loop() {
  if (formatAsk_ && !optionPopup.isActive()) {
    formatAsk_ = false;
    confirmFormatAgain();
  }
  UiListActivity::loop();
  if (page_ != SettingPage::Network || !cellular::present()) return;
  const uint32_t shown = cellSignature();
  if (shown == cellShown_) return;
  cellShown_ = shown;
  requestUpdate();
}

bool SettingsActivity::handleCustomInput() {
  return optionPopup.handleInput(mappedInput, [this] { requestUpdate(); });
}

void SettingsActivity::toggleCurrentSetting() {
  mappedInput.resetHomeButtonInput();
  const int selectedSetting = nav.selected.load();
  if (selectedSetting < 0 || selectedSetting >= settingsCount) {
    return;
  }

  const auto& setting = settings_[selectedSetting];
  const auto changedValue = setting.valuePtr;
  const bool sleepScreenChanged = setting.valuePtr == &CrossPointSettings::sleepScreen;
  const bool quickResumeTimeoutChanged = setting.valuePtr == &CrossPointSettings::quickResumeSleepScreen;

  if (setting.nameId == StrId::STR_CFG_TIME_SYNC) {
    toggleReadingTimeSync();
    return;
  }

  if (setting.type == SettingType::ACTION) {
    runAction(setting);
    return;
  }

  if (setting.type == SettingType::VALUE && setting.valuePtr != nullptr) {
    openValueDialog(setting);
    return;
  }

  if (setting.type == SettingType::TOGGLE && setting.valuePtr != nullptr) {
    SETTINGS.*(setting.valuePtr) = SETTINGS.*(setting.valuePtr) ? 0 : 1;
  } else if (setting.type == SettingType::ENUM &&
             (setting.valuePtr != nullptr || (setting.valueGetter && setting.valueSetter))) {
    // Every choice opens the picker, two options or twenty.
    const int current = setting.valuePtr ? SETTINGS.*(setting.valuePtr) : setting.valueGetter();
    auto onSelect = [this, valuePtr = setting.valuePtr, valueSetter = setting.valueSetter, sleepScreenChanged,
                     quickResumeTimeoutChanged](const int idx) {
      if (valuePtr)
        SETTINGS.*valuePtr = static_cast<uint8_t>(idx);
      else
        valueSetter(static_cast<uint8_t>(idx));
      syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
      SETTINGS.saveToFile();
      applySettingChange(valuePtr);
    };
    if (!setting.enumStringValues.empty()) {
      optionPopup.show(setting.nameId, setting.enumStringValues, current, std::move(onSelect));
    } else {
      const auto labels = setting.enumLabels();
      optionPopup.show(setting.nameId, labels.data(), static_cast<int>(labels.size()), current, std::move(onSelect));
    }
    requestUpdate();
    return;
  } else {
    return;
  }

  syncQuickResumeTimeoutForSleepScreen(sleepScreenChanged, quickResumeTimeoutChanged);
  SETTINGS.saveToFile();
  applySettingChange(changedValue);
}

void SettingsActivity::syncQuickResumeTimeoutForSleepScreen(bool sleepScreenChanged, bool quickResumeTimeoutChanged) {
  if (quickResumeTimeoutChanged) {
    preserveQuickResumeTimeoutOn =
        SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
    quickResumeTimeoutAutoEnabled = false;
  }

  if (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME) {
    if (SETTINGS.quickResumeSleepScreen != CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT) {
      SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
      quickResumeTimeoutAutoEnabled = !preserveQuickResumeTimeoutOn;
    } else if (sleepScreenChanged && !preserveQuickResumeTimeoutOn) {
      quickResumeTimeoutAutoEnabled = true;
    }
    return;
  }

  if (sleepScreenChanged && quickResumeTimeoutAutoEnabled && !preserveQuickResumeTimeoutOn) {
    SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_NEVER;
    quickResumeTimeoutAutoEnabled = false;
  }
}

void SettingsActivity::toggleReadingTimeSync() {
  if (!weread::installed()) return;
  if (SETTINGS.wereadReadingTimeSync.exchange(false)) {
    SETTINGS.saveToFile();
    rebuildSettingsLists();
    requestUpdate();
    return;
  }

  auto dialog = makeUniqueNoThrow<WeReadReadingTimeConsentActivity>(renderer, mappedInput);
  if (!dialog) {
    LOG_ERR("SETTINGS", "OOM: reading-time consent");
    return;
  }
  startActivityForResult(std::move(dialog), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      requestUpdate();
      return;
    }
    if (!weread::installed()) return;
    if (!WeReadReadingTimePolicy::transportAvailable()) {
      SETTINGS.wereadReadingTimeSync.store(false);
      rebuildSettingsLists();
      auto notice = makeUniqueNoThrow<WeReadTextActivity>(renderer, mappedInput, tr(STR_CFG_TIME_SYNC),
                                                          tr(STR_CFG_TIME_UNAVAILABLE));
      if (notice)
        startActivityForResult(std::move(notice), [this](const ActivityResult&) { requestUpdate(); });
      else
        LOG_ERR("SETTINGS", "OOM: reading-time unavailable notice");
      requestUpdate();
      return;
    }
    SETTINGS.wereadReadingTimeSync.store(true);
    if (!SETTINGS.saveToFile()) {
      SETTINGS.wereadReadingTimeSync.store(false);
      LOG_ERR("SETTINGS", "Could not save reading-time consent");
    }
    rebuildSettingsLists();
    requestUpdate();
  });
}

// Numbers: the slider dialog ([-] [+] on touch, front/side buttons step fine/coarse).
void SettingsActivity::openValueDialog(const SettingInfo& setting) {
  const auto valuePtr = setting.valuePtr;
  const auto& range = setting.valueRange;
  const int step = std::max<int>(1, range.step);
  auto dialog = makeUniqueNoThrow<IntervalSelectionActivity>(
      renderer, mappedInput, "SettingValue", setting.nameId, SETTINGS.*valuePtr, range.min, range.max, step,
      std::max<int>(step, setting.largeStep), setting.valueFormatId, false, setting.maxLabelId);
  if (!dialog) {
    LOG_ERR("SETTINGS", "OOM: value dialog");
    return;
  }
  startActivityForResult(std::move(dialog), [this, valuePtr](const ActivityResult& result) {
    if (!result.isCancelled) {
      const auto value = static_cast<uint8_t>(std::get<IntervalResult>(result.data).value);
      if (valuePtr == &CrossPointSettings::speakerVolume)
        voice::setSpeakerVolume(value);  // also the live audio level
      else
        SETTINGS.*valuePtr = value;
      SETTINGS.saveToFile();
    }
    requestUpdate();
  });
}

// Pushes a child screen; on return the page re-reads what it may have changed.
void SettingsActivity::openChild(std::unique_ptr<Activity> child, const char* what) {
  if (!child) {
    LOG_ERR("SETTINGS", "OOM: %s", what);
    return;
  }
  startActivityForResult(std::move(child), [this](const ActivityResult&) {
    rebuildSettingsLists();
    requestUpdate();
  });
}

void SettingsActivity::runAction(const SettingInfo& setting) {
  auto& r = renderer;
  auto& in = mappedInput;
  switch (setting.action) {
    case SettingAction::OpenPage:
      openChild(makeUniqueNoThrow<SettingsActivity>(r, in, setting.target), "SettingsActivity");
      return;
    case SettingAction::Network: {
      // The tap is the explicit request that resumes a paused auto-join.
      if (bobo::net::autoReconnectPaused()) bobo::net::noteUserRequest();
      auto activity = makeUniqueNoThrow<WifiSelectionActivity>(r, in, false);
      if (!activity) {
        LOG_ERR("SETTINGS", "OOM: WifiSelectionActivity");
        return;
      }
      startActivityForResult(std::move(activity), [this](const ActivityResult&) {
        SETTINGS.saveToFile();
        if (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_OFFLINE)
          bobo::net::shutdown();
        else if (!bobo::net::online())
          bobo::net::request();
        requestUpdate();
      });
      return;
    }
    case SettingAction::BoBoAccount:
      openChild(makeUniqueNoThrow<BoBoAccountActivity>(r, in), "BoBoAccountActivity");
      return;
    case SettingAction::CellStatus:
      // Search again: a running link restarts (the tray counts again); one that is not up starts.
      if (cellular::selected()) {
        cellular::retry();
        if (!cellular::running()) bobo::net::request();
      }
      requestUpdate();
      return;
    case SettingAction::LightPanel:
      openChild(makeUniqueNoThrow<FrontlightPanelActivity>(r, in), "FrontlightPanelActivity");
      return;
    case SettingAction::TextSettings:
      sdFontSystem.refreshIfDirty();
      // TextSettingsActivity saves each change itself.
      openChild(makeUniqueNoThrow<TextSettingsActivity>(r, in, &sdFontSystem.registry(),
                                                        TextSettingsActivity::Tab::Family),
                "TextSettingsActivity");
      return;
    case SettingAction::FontLibrary:
      openChild(makeUniqueNoThrow<FontDownloadActivity>(r, in), "FontDownloadActivity");
      return;
    case SettingAction::RemapFrontButtons:
      openChild(makeUniqueNoThrow<ButtonRemapActivity>(r, in), "ButtonRemapActivity");
      return;
    case SettingAction::WeReadSyncStatus:
      if (!weread::installed()) return;
      openChild(makeUniqueNoThrow<WeReadSyncStatusActivity>(r, in), "WeReadSyncStatusActivity");
      return;
    case SettingAction::WeReadAccount:
      if (!weread::installed()) return;
      openChild(makeUniqueNoThrow<WeReadAccountActivity>(r, in), "WeReadAccountActivity");
      return;
    case SettingAction::AiAssistant:
      openChild(makeUniqueNoThrow<AiSettingsActivity>(r, in), "AiSettingsActivity");
      return;
    case SettingAction::Language:
      // Row labels are translated in rebuildRowItems(); openChild rebuilds them.
      openChild(makeUniqueNoThrow<LanguageSelectActivity>(r, in), "LanguageSelectActivity");
      return;
    case SettingAction::ArcMenuHand:
      openChild(makeUniqueNoThrow<ArcMenuSettingsActivity>(r, in), "ArcMenuSettingsActivity");
      return;
    case SettingAction::Timezone:
      openChild(makeUniqueNoThrow<TimezonePickerActivity>(r, in), "TimezonePickerActivity");
      return;
    case SettingAction::ClockSync:
      openChild(makeUniqueNoThrow<ClockSyncActivity>(r, in), "ClockSyncActivity");
      return;
    case SettingAction::CheckForUpdates:
      openChild(makeUniqueNoThrow<OtaUpdateActivity>(r, in), "OtaUpdateActivity");
      return;
    case SettingAction::ClearSkippedUpdate:
      LOG_INF("SETTINGS", "Prompting again for skipped build %u", static_cast<unsigned>(SETTINGS.skippedUpdateBuild));
      SETTINGS.skippedUpdateBuild = 0;
      SETTINGS.saveToFile();
      rebuildSettingsLists();
      return;
    case SettingAction::SdFirmwareUpdate:
      openChild(makeUniqueNoThrow<SdFirmwareUpdateActivity>(r, in), "SdFirmwareUpdateActivity");
      return;
    case SettingAction::BooksAndCache:
      openChild(makeUniqueNoThrow<WeReadStorageActivity>(r, in), "WeReadStorageActivity");
      return;
    case SettingAction::Support:
      openChild(makeUniqueNoThrow<SupportActivity>(r, in), "SupportActivity");
      return;
    case SettingAction::About:
      openChild(makeUniqueNoThrow<AboutActivity>(r, in), "AboutActivity");
      return;
    case SettingAction::ResetDefaults:
      confirmReset();
      return;
    case SettingAction::Posters:
      openChild(makeUniqueNoThrow<HuabaoActivity>(r, in), "HuabaoActivity");
      return;
    case SettingAction::Bluetooth:
      openChild(makeUniqueNoThrow<BluetoothSettingsActivity>(r, in), "BluetoothSettingsActivity");
      return;
    case SettingAction::AiAbilities:
      openChild(makeUniqueNoThrow<AiAbilitiesActivity>(r, in), "AiAbilitiesActivity");
      return;
    case SettingAction::Onboarding:
      // The guide opens over this page and ends on Home.
      onboarding::replay();
      return;
    case SettingAction::FactoryReset:
      confirmFactoryReset();
      return;
    case SettingAction::FormatSd:
      confirmFormat();
      return;
    case SettingAction::PanelVcom:
#if FREEINK_DEVICE_METALIO_EINK4PLUS
      openChild(makeUniqueNoThrow<PanelVcomActivity>(r, in), "PanelVcomActivity");
#endif
      return;
    case SettingAction::PanelPower:
      return;
    case SettingAction::PanelText:
      return;
    case SettingAction::ReaderEngines:
      openChild(makeUniqueNoThrow<ReaderEnginesActivity>(r, in), "ReaderEnginesActivity");
      return;
    case SettingAction::None:
      return;
  }
}

// 恢复出厂状态: one question (the books and photos stay). The job runs at the
// next start (util/FactoryReset).
void SettingsActivity::confirmFactoryReset() {
  const char* options[] = {tr(STR_CANCEL), tr(STR_FACTORY_RESET_CONFIRM)};
  optionPopup.showMessage(tr(STR_FACTORY_RESET), tr(STR_FACTORY_RESET_ASK), options, 2, 0, [this](const int index) {
    if (index == 1) factory::showAndRestart(renderer, factory::Job::Reset);
  });
  requestUpdate();
}

// 格式化 SD 卡: two questions (everything on the card goes). A popup is not reopened
// from its own callback: loop() asks the second once the first has closed.
void SettingsActivity::confirmFormat() {
  const char* options[] = {tr(STR_CANCEL), tr(STR_FORMAT_SD_CONFIRM)};
  optionPopup.showMessage(tr(STR_FORMAT_SD), tr(STR_FORMAT_SD_ASK), options, 2, 0, [this](const int index) {
    if (index == 1) formatAsk_ = true;
  });
  requestUpdate();
}

void SettingsActivity::confirmFormatAgain() {
  const char* options[] = {tr(STR_CANCEL), tr(STR_FORMAT_SD_CONFIRM)};
  optionPopup.showMessage(tr(STR_FORMAT_SD), tr(STR_FORMAT_SD_ASK2), options, 2, 0, [this](const int index) {
    if (index == 1) factory::showAndRestart(renderer, factory::Job::Format);
  });
  requestUpdate();
}

void SettingsActivity::confirmReset() {
  const char* options[] = {tr(STR_CANCEL), tr(STR_SET3_RESET_CONFIRM)};
  optionPopup.showMessage(tr(STR_SET3_RESET), tr(STR_SET3_RESET_ASK), options, 2, 0, [this](const int index) {
    if (index == 1) resetToDefaults();
  });
  requestUpdate();
}

// Every table setting back to its default, except the light (the control
// center's live state) and the persisted-only clock state. Accounts, Wi-Fi,
// the AI service, the language and the time zone live outside the table and
// are kept.
void SettingsActivity::resetToDefaults() {
  const auto fresh = SettingsDefaults::make();
  if (!fresh) {
    LOG_ERR("SETTINGS", "OOM: default settings");
    return;
  }
  const CrossPointSettings& d = *fresh;
  for (const auto& s : getSettingsList()) {
    if (!s.valuePtr || s.keepOnReset || s.page == SettingPage::None) continue;
    SETTINGS.*(s.valuePtr) = d.*(s.valuePtr);
  }
  // Persisted next to the table (CrossPointSettings::toJson).
  SETTINGS.fontPointSize = d.fontPointSize;
  memcpy(SETTINGS.sdFontFamilyName, d.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName));
  memcpy(SETTINGS.latinFontFamilyName, d.latinFontFamilyName, sizeof(SETTINGS.latinFontFamilyName));
  SETTINGS.frontButtonBack = d.frontButtonBack;
  SETTINGS.frontButtonConfirm = d.frontButtonConfirm;
  SETTINGS.frontButtonLeft = d.frontButtonLeft;
  SETTINGS.frontButtonRight = d.frontButtonRight;
  SETTINGS.wereadReadingTimeSync.store(false);
  SETTINGS.skippedUpdateBuild = 0;
  voice::setSpeakerVolume(d.speakerVolume);
  SETTINGS.saveToFile();
  LOG_INF("SETTINGS", "Settings reset to defaults");
  timezones::applyToClock();
  applySettingChange(&CrossPointSettings::wereadNetworkMode);
  rebuildSettingsLists();
  requestUpdate();
}

void SettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  int bottom = metrics.buttonHintsHeight;
  if (page_ == SettingPage::StatusBar) bottom += statusBarPreviewBand();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(bottom), 0});
  screen.takeTop(chrome::kGrid, 0);  // air under the header's rule

  // rowItems_ (label, heading, actionValue) was built by rebuildRowItems();
  // only the live switch state and value are refreshed here, assigning into
  // the existing rowValues_ strings (no vector growth). A value is cut to its
  // share of the row so the title keeps its room.
  const int side = metrics.contentSidePadding;
  const int valueMax = (renderer.getScreenWidth() - 2 * (side + kTextInset)) * kValuePercent / 100;
  for (size_t i = 0; i < settings_.size(); i++) {
    const auto& setting = settings_[i];
    auto& item = rowItems_[i];
    if (isSwitch(setting) && (setting.valuePtr || setting.valueGetter)) {
      GUI.setCheckboxRow(item, setting.valuePtr ? SETTINGS.*(setting.valuePtr) != 0 : setting.valueGetter() != 0);
      continue;
    }
    // Choices, numbers and links: the value, then drawSections()'s chevron.
    item.toggle = false;
    rowValues_[i] = renderer.truncatedText(SMALL_FONT_ID, rowValue(setting).c_str(), valueMax);
    item.value = rowValues_[i].c_str();
  }

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  // The title, then at the right the value (and the chevron's room after it)
  // or the switch.
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;  // a long title (English) wraps and its row grows
  props.valueText = screen.theme().smallText;
  props.valueInset = static_cast<int16_t>(chrome::kChevronWidth + chrome::kGrid);
  props.rowHeight = kRowH;
  props.rowPaddingY = kRowPadY;
  props.rowGap = 0;
  props.rowInset = static_cast<int16_t>(side);
  props.sidePadding = kTextInset;
  props.separatorPaint = fui::Paint::solid(fui::Color::Black);
  // A heading's room: the label line and the air under it; sections apart.
  props.headerText = screen.theme().smallText;
  props.headerRowHeight = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + kLabelGap);
  props.headerUnderline = false;
  props.sectionGap = kSectionGap;
  // The rows are not filled: they sit on drawSections()'s cards.
  props.rowStyles = fui::selectedPlainListRowStyles();
  props.rowStyles.normal.background = fui::Paint::none();
  props.rowStyles.selected.background = fui::Paint::none();
  props.rowStyles.disabled.background = fui::Paint::none();
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    // No visible selection on touch, so don't let list() keep scrolling to it.
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  applyThemeListToggles(props, true);
  drawSections(screen, props);
  screen.list(props);
}

// What goes around the rows list() draws next: a hairline card per section
// with its letter-spaced label above it, the chevrons of the rows that open
// something, and the button cursor. Laid out the way list() lays out the rows
// (navList does the same for a single card).
void SettingsActivity::drawSections(UiScreen& screen, const fui::ListProps& props) {
  const fui::Rect rect = screen.body();
  const int cardX = rect.x + props.rowInset;
  const int cardW = rect.width - props.rowInset * 2;
  const int bottom = rect.y + rect.height;
  const int chevronRight = cardX + cardW - props.sidePadding;
  const auto outline = [&](const int top, const int end) {
    if (end > top) renderer.drawRoundedRect(cardX, top, cardW, end - top, chrome::kHairline, chrome::kCardRadius, true);
  };
  int y = rect.y;
  int cardTop = y;
  for (int i = props.topIndex; i < static_cast<int>(props.count); ++i) {
    const fui::ListItem& item = props.items[i];
    const bool heading = item.sectionHeading && item.sectionHeading[0];
    const int pad = heading && i != props.topIndex ? props.sectionGap : 0;
    const int headingH = heading ? pad + props.headerRowHeight + props.rowGap : 0;
    const auto row =
        fui::measureListRow(screen.target(), screen.frame().assets(), static_cast<int16_t>(cardW), props, item);
    if (y + headingH + row.height > bottom) break;
    if (heading) {
      outline(cardTop, y);
      chrome::sectionLabel(renderer, cardX, y + pad, I18N.get(rowSections_[i]));
      y += headingH;
      cardTop = y;
    }
    const int centerY = y + row.height / 2;
    if (!item.toggle) chrome::chevron(renderer, chevronRight, centerY);
    if (i == props.selectedIndex) renderer.fillRect(cardX - kBarInset, centerY - kBarH / 2, kBarW, kBarH, true);
    y += row.height + props.rowGap;
  }
  outline(cardTop, y);
}

const char* SettingsActivity::headerTitle() const { return I18N.get(settingPageTitle(page_)); }

void SettingsActivity::drawFooter() {
  UiListActivity::drawFooter();
  if (page_ != SettingPage::StatusBar) return;
  // The live status bar, as the reader would draw it with these settings.
  const auto& metrics = UITheme::getInstance().getMetrics();
  std::string title;
  if (SETTINGS.statusBarTitle == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE) {
    title = tr(STR_EXAMPLE_BOOK);
  } else if (SETTINGS.statusBarTitle == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE) {
    title = tr(STR_EXAMPLE_CHAPTER);
  }
  GUI.drawStatusBar(renderer, 75, 8, 32, title, metrics.buttonHintsHeight, 0, false);
  renderer.drawCenteredText(UI_10_FONT_ID,
                            renderer.getScreenHeight() - UITheme::getInstance().getStatusBarHeight() -
                                metrics.buttonHintsHeight - kPreviewTextPadding,
                            tr(STR_PREVIEW));
}

void SettingsActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
