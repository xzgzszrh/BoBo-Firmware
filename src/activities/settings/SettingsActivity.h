#pragma once
#include <I18n.h>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

// The page a setting lives on. One table (SettingsList.h) places every setting
// on one page; the device pages, the web settings page (one card per page) and
// settings.json all read it. A device screen may list several pages, one
// section each (settingScreenPages). The values are numbers outside the
// firmware too (GO_SETTINGS:<n>, the control center's keys): append, never reorder.
enum class SettingPage : uint8_t {
  None,          // persisted only: on neither the device nor the web page
  Root,          // 设置: 账号与连接, AI, 设备, 通用
  Network,       // WLAN
  Display,       // 显示与锁屏: lists 首页 and 锁屏 after its own rows
  Home,          // 首页
  Sleep,         // 锁屏
  Controls,      // 按键与手势
  Reading,       // 阅读: lists 微信读书 after its own rows
  WeRead,        // 微信读书
  SoundAi,       // 声音与触感 (the AI assistant moved to the root)
  TimeLanguage,  // 语言与时间
  System,
  // Sub-pages.
  StatusBar,  // 阅读 › 状态栏
  HomeKey,    // 按键与触控 › 主页键
  Text,       // 阅读 › 文字与排版, drawn by TextSettingsActivity
  Light,      // 显示与灯光 › 灯光, drawn by the control center's light panel
  BoBoRead,   // BoBo阅读's 设置 tab (BoBoReadActivity); a card on the web page
  Bluetooth,  // 声音与蓝牙, drawn by BluetoothSettingsActivity; a card on the web page
  Count
};

// The page's title (header, root row, web card).
inline StrId settingPageTitle(const SettingPage page) {
  switch (page) {
    case SettingPage::Network:
      return StrId::STR_SET3_WLAN;
    case SettingPage::Display:
      return StrId::STR_SET4_DISPLAY;
    case SettingPage::Home:
      return StrId::STR_SET3_HOME;
    case SettingPage::Sleep:
      return StrId::STR_SET4_LOCK;
    case SettingPage::Controls:
      return StrId::STR_SET4_CONTROLS;
    case SettingPage::Reading:
      return StrId::STR_SET3_READING;
    case SettingPage::WeRead:
      return StrId::STR_CFG_WEREAD;
    case SettingPage::SoundAi:
      return StrId::STR_SET4_SOUND;
    case SettingPage::TimeLanguage:
      return StrId::STR_SET4_LANGUAGE_TIME;
    case SettingPage::System:
      return StrId::STR_SET3_SYSTEM;
    case SettingPage::StatusBar:
      return StrId::STR_SET3_STATUS_BAR;
    case SettingPage::HomeKey:
      return StrId::STR_HOME_BUTTON;
    case SettingPage::Text:
      return StrId::STR_TEXT_SETTINGS;
    case SettingPage::Light:
      return StrId::STR_SET3_LIGHT;
    case SettingPage::BoBoRead:
      return StrId::STR_BOBOREAD_APP;
    case SettingPage::Bluetooth:
      return StrId::STR_BT_SETTINGS_TITLE;
    default:
      return StrId::STR_SET3_TITLE;
  }
}

enum class SettingType { TOGGLE, ENUM, ACTION, VALUE, STRING };

enum class SettingAction : uint8_t {
  None,
  OpenPage,  // SettingInfo::target
  Network,
  BoBoAccount,
  LightPanel,
  TextSettings,
  FontLibrary,
  RemapFrontButtons,
  WeReadSyncStatus,
  WeReadAccount,
  AiAssistant,
  Language,
  Timezone,
  ClockSync,
  CheckForUpdates,
  ClearSkippedUpdate,
  SdFirmwareUpdate,
  BooksAndCache,
  Support,
  About,
  ResetDefaults,
  Posters,  // the 画报 app (it manages what the lock screen shows)
  Bluetooth,  // 声音与蓝牙 (BluetoothSettingsActivity)
  AiAbilities,  // AI 能力 (AiAbilitiesActivity)
  Onboarding,   // 新手引导: the first-run guide again (onboarding::replay)
  CellStatus,   // 4G 状态: the link's state; a tap searches again (cellular::retry)
  FactoryReset,  // 恢复出厂状态 (util/FactoryReset): asked once, done at the next start
  PanelVcom,     // 屏幕电压 (PanelVcomActivity), raw-parallel panels only
  PanelPower,    // 屏幕断电测试 (PanelPowerActivity), raw-parallel panels only
  PanelText,     // 文字细腻度测试 (PanelTextActivity), raw-parallel panels only
  FormatSd,      // 格式化 SD 卡 (util/FactoryReset): asked twice, done at the next start
  ArcMenuHand,   // 快捷菜单 (ArcMenuSettingsActivity: 惯用手 + the picture)
  ReaderEngines,  // 阅读引擎 (ReaderEnginesActivity, API 8): which app opens each book format
};

// Hardware a setting needs. Entries a board lacks (touch, buttons, Home key,
// tilt) are left out of getSettingsList() entirely; the clock is probed at
// run time, so clock entries are always persisted and only hidden.
enum SettingBoard : uint16_t {
  kAnyBoard = 0,
  kTouchBoard = 1 << 0,
  kButtonBoard = 1 << 1,  // no touch panel
  kHomeKeyBoard = 1 << 2,
  kTiltBoard = 1 << 3,
  kClockBoard = 1 << 4,
  kNoHomeKeyBoard = 1 << 5,  // persisted everywhere, shown only without a Home key
  kCellBoard = 1 << 6,       // persisted everywhere, shown once the 4G module answered (cellular::present)
  kInk4Board = 1 << 7,       // persisted everywhere, shown where the panel takes a 16-level page (supportsInk4)
  kAnimBoard = 1 << 8,       // persisted everywhere, shown where the panel animates (displayanim::supported)
};

struct SettingInfo {
  StrId nameId = StrId::STR_NONE_OPT;
  SettingType type = SettingType::ACTION;
  SettingPage page = SettingPage::None;
  uint8_t CrossPointSettings::* valuePtr = nullptr;
  std::vector<StrId> enumValues;
  std::span<const StrId> staticEnumValues;
  std::vector<std::string> enumStringValues;  // runtime alternative to StrId enumValues (for SD card fonts etc.)
  SettingAction action = SettingAction::None;
  SettingPage target = SettingPage::None;  // the page an OpenPage row opens

  struct ValueRange {
    uint8_t min;
    uint8_t max;
    uint8_t step;
  };
  ValueRange valueRange = {};
  // VALUE dialog: readout format ("%u 分钟"), the label shown at max ("永不")
  // and the coarse step of the side buttons.
  StrId valueFormatId = StrId::STR_NONE_OPT;
  StrId maxLabelId = StrId::STR_NONE_OPT;
  uint8_t largeStep = 0;

  const char* key = nullptr;  // settings.json / web API key (nullptr: device-only row)
  StrId hintId = StrId::STR_NONE_OPT;  // what a switch does (the 声音与蓝牙 page shows it)
  uint16_t board = kAnyBoard;          // SettingBoard bits
  bool obfuscated = false;             // Save/load via base64 obfuscation (passwords)
  bool webHidden = false;              // device only: changing it needs a device-side effect
  bool keepOnReset = false;            // 恢复默认设置 leaves it alone
  bool heading = false;                // a section label, not a row (SettingInfo::Heading)

  // Direct char[] string fields (for settings stored in CrossPointSettings)
  size_t stringOffset = 0;
  size_t stringMaxLen = 0;

  // Dynamic accessors (for settings stored outside CrossPointSettings)
  std::function<uint8_t()> valueGetter;
  std::function<void(uint8_t)> valueSetter;
  std::function<std::string()> stringGetter;
  std::function<void(const std::string&)> stringSetter;

  SettingInfo& withObfuscated() {
    obfuscated = true;
    return *this;
  }
  SettingInfo& withHint(const StrId hint) {
    hintId = hint;
    return *this;
  }
  SettingInfo& on(const uint16_t boards) {
    board = boards;
    return *this;
  }
  SettingInfo& deviceOnly() {
    webHidden = true;
    return *this;
  }
  SettingInfo& keptOnReset() {
    keepOnReset = true;
    return *this;
  }
  SettingInfo& withFormat(const StrId format, const StrId maxLabel, const uint8_t coarseStep) {
    valueFormatId = format;
    maxLabelId = maxLabel;
    largeStep = coarseStep;
    return *this;
  }

  std::span<const StrId> enumLabels() const {
    return staticEnumValues.empty() ? std::span<const StrId>(enumValues) : staticEnumValues;
  }
  int optionCount() const {
    return enumStringValues.empty() ? static_cast<int>(enumLabels().size()) : static_cast<int>(enumStringValues.size());
  }

  static SettingInfo Toggle(StrId nameId, uint8_t CrossPointSettings::* ptr, const char* key, SettingPage page) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::TOGGLE;
    s.valuePtr = ptr;
    s.key = key;
    s.page = page;
    return s;
  }

  static SettingInfo Enum(StrId nameId, uint8_t CrossPointSettings::* ptr, std::vector<StrId> values,
                          const char* key, SettingPage page) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::ENUM;
    s.valuePtr = ptr;
    s.enumValues = std::move(values);
    s.key = key;
    s.page = page;
    return s;
  }

  static SettingInfo StaticEnum(StrId nameId, uint8_t CrossPointSettings::* ptr, std::span<const StrId> values,
                                const char* key, SettingPage page) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::ENUM;
    s.valuePtr = ptr;
    s.staticEnumValues = values;
    s.key = key;
    s.page = page;
    return s;
  }

  static SettingInfo Value(StrId nameId, uint8_t CrossPointSettings::* ptr, const ValueRange valueRange,
                           const char* key, SettingPage page) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::VALUE;
    s.valuePtr = ptr;
    s.valueRange = valueRange;
    s.key = key;
    s.page = page;
    return s;
  }

  // A row that opens a screen or runs a one-shot.
  static SettingInfo Action(StrId nameId, SettingPage page, SettingAction action,
                            StrId hint = StrId::STR_NONE_OPT) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::ACTION;
    s.page = page;
    s.action = action;
    s.hintId = hint;
    return s;
  }

  // A row that opens another settings page, named after it.
  static SettingInfo Link(SettingPage page, SettingPage target, StrId hint = StrId::STR_NONE_OPT) {
    SettingInfo s = Action(settingPageTitle(target), page, SettingAction::OpenPage, hint);
    s.target = target;
    return s;
  }

  // A section label: the rows after it on its page, up to the next label, sit
  // on one card under it. Device pages only (no key: not persisted, not on the
  // web page).
  static SettingInfo Heading(StrId label, SettingPage page) {
    SettingInfo s = Action(label, page, SettingAction::None);
    s.heading = true;
    return s;
  }

  static SettingInfo String(StrId nameId, const char* ptr, size_t maxLen, const char* key, SettingPage page) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::STRING;
    s.stringOffset = (size_t)ptr - (size_t)&SETTINGS;
    s.stringMaxLen = maxLen;
    s.key = key;
    s.page = page;
    return s;
  }

  static SettingInfo DynamicEnum(StrId nameId, std::vector<StrId> values, std::function<uint8_t()> getter,
                                 std::function<void(uint8_t)> setter, const char* key = nullptr,
                                 SettingPage page = SettingPage::None) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::ENUM;
    s.enumValues = std::move(values);
    s.valueGetter = std::move(getter);
    s.valueSetter = std::move(setter);
    s.key = key;
    s.page = page;
    return s;
  }

  static SettingInfo DynamicString(StrId nameId, std::function<std::string()> getter,
                                   std::function<void(const std::string&)> setter, const char* key,
                                   SettingPage page) {
    SettingInfo s;
    s.nameId = nameId;
    s.type = SettingType::STRING;
    s.stringGetter = std::move(getter);
    s.stringSetter = std::move(setter);
    s.key = key;
    s.page = page;
    return s;
  }
};

// The Wi-Fi state as the WLAN page shows it ("已连接 · SSID",
// "自动连接已暂停 · 点按重试", ...).
std::string settingsWifiStatus();
// The voice service in use, as 设置 › AI 助手 and 我的 › 助手 name it.
std::string settingsAiService();

// The pages a settings screen lists, in order: 显示与锁屏 lists 首页 and 锁屏
// too, 阅读 lists 微信读书. Every page keeps its own rows: the web page shows
// them on its card, and a page opened by itself (微信读书 from its app) shows
// just them.
std::vector<SettingPage> settingScreenPages(SettingPage page);

// One settings screen:
// the rows of its pages on hairline cards of 48 px rows, a card per section
// under its SettingInfo::Heading label (none when the screen has one section).
// A row shows its current value at the right, then a chevron when it opens
// something: choices open an OptionPopup, numbers the slider dialog, links the
// page or screen they name; switches flip in place. Changes are saved at once.
class SettingsActivity final : public UiListActivity {
 public:
  explicit SettingsActivity(GfxRenderer& renderer, MappedInputManager& input, SettingPage page = SettingPage::Root);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  SettingPage page_;
  uint32_t cellShown_ = 0;  // the 4G state the network page last drew (cellSignature)
  int settingsCount = 0;
  std::vector<SettingInfo> settings_;
  std::vector<StrId> rowSections_;  // the label above row i; STR_NONE_OPT inside a section
  std::vector<std::string> rowValues_;
  std::vector<freeink::ui::ListItem> rowItems_;
  std::string aiAbilities_;  // the root's AI 能力 value (aiabilities::summary)
  bool preserveQuickResumeTimeoutOn = false, quickResumeTimeoutAutoEnabled = false;
  OptionPopup optionPopup;
  // 格式化 SD 卡's first question was answered: loop() asks again once that popup is gone.
  bool formatAsk_ = false;
  int listCount() const override { return settingsCount; }
  void buildScreen(UiScreen& screen) override;
  void drawSections(UiScreen& screen, const freeink::ui::ListProps& props);
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  void onBackButton() override;
  void rebuildSettingsLists();
  void rebuildRowItems();
  static void appendPageRows(SettingPage page, std::vector<SettingInfo>& rows);
  void applySettingChange(uint8_t CrossPointSettings::* valuePtr);
  void toggleCurrentSetting();
  void runAction(const SettingInfo& setting);
  void openChild(std::unique_ptr<Activity> child, const char* what);
  void toggleReadingTimeSync();
  void openValueDialog(const SettingInfo& setting);
  void confirmReset();
  void resetToDefaults();
  void confirmFactoryReset();
  void confirmFormat();
  void confirmFormatAgain();
  void syncQuickResumeTimeoutForSleepScreen(bool sleepScreenChanged, bool quickResumeTimeoutChanged);
  static bool isSwitch(const SettingInfo& setting);
  std::string rowValue(const SettingInfo& setting) const;
  const char* headerTitle() const override;
  void drawFooter() override;
};
