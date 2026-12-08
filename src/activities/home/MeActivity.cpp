#include "MeActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>

#include <cstdio>
#include <string>

#include "CrossPointSettings.h"
#include "activities/ai/AiAbilitiesActivity.h"
#include "activities/ai/AiSettingsActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/settings/SettingsActivity.h"
#include "ai/CapsuleQueue.h"
#include "ai/VoiceAssistant.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "audio/BluetoothAudio.h"
#include "components/AppIconUi.h"
#include "components/MainTabBarHelper.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "planner/Planner.h"
#include "reading/ReadingStats.h"

namespace {

// "BoBo AI · 已就绪": the voice service in use, and whether it can answer
// (the BoBo services are billed to the account, so they need it).
std::string assistantValue(const bool bound) {
  const auto route = static_cast<voice::Route>(SETTINGS.aiVoiceRoute);
  const std::string service = settingsAiService();
  if (route == voice::Route::Off) return service;
  char line[96];
  snprintf(line, sizeof(line),
           route == voice::Route::Cloud && !bound ? tr(STR_ME4_AI_SIGN_IN_FMT) : tr(STR_ME4_AI_READY_FMT),
           service.c_str());
  return line;
}

// One 今天 reading; "--" while it is not known.
void setStat(meui::Data& d, const int i, const bool known, const int value, const char* unit, const char* label) {
  if (known)
    snprintf(d.statValue[i], sizeof(d.statValue[i]), "%d", value);
  else
    snprintf(d.statValue[i], sizeof(d.statValue[i]), "--");
  d.statUnit[i] = unit;
  d.statLabel[i] = label;
}

// Minutes, in hours from 1000 on so three digits keep it inside its column.
void setMinutes(meui::Data& d, const int i, const bool known, const int minutes, const char* label) {
  const bool hours = minutes >= 1000;
  setStat(d, i, known, hours ? minutes / 60 : minutes, hours ? tr(STR_ME_UNIT_HOURS) : tr(STR_ME_UNIT_MINUTES),
          label);
}

// "Wi-Fi 已连接 · 蓝牙未连接" (no Bluetooth part on boards without the module).
std::string connectionStatus() {
  std::string line = bobo::net::wifi::connected() ? tr(STR_ME4_WIFI_ON) : tr(STR_ME4_WIFI_OFF);
  if (bt::supported()) (line += " \xC2\xB7 ") += bt::headsetConnected() ? tr(STR_ME4_BT_ON) : tr(STR_ME4_BT_OFF);
  return line;
}

}  // namespace

void MeActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock stateLock;
    selected_ = meui::kProfile;
    load();
  }
  requestUpdate();
}

meui::Metrics MeActivity::metrics() const {
  const auto& theme = UITheme::getInstance().getMetrics();
  meui::Metrics m;
  m.width = renderer.getScreenWidth();
  m.height = renderer.getScreenHeight();
  m.top = theme.topPadding + theme.headerHeight;
  m.side = theme.contentSidePadding;
  m.tabTop = m.height - MainTabBarHelper::TAB_BAR_HEIGHT;
  m.contentBottom = m.tabTop - MainTabBarHelper::ORB_CONTENT_RISE;
  const auto orb = MainTabBarHelper::getAppsOrbRect(renderer);
  m.plateLeft = orb.x + orb.width + MainTabBarHelper::ORB_HALO + MainTabBarHelper::ORB_ACTIVE_GAP;
  m.smallH = renderer.getLineHeight(SMALL_FONT_ID);
  m.bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  m.titleH = renderer.getLineHeight(UI_12_FONT_ID);
  m.statCap = meui::statCap(renderer);
  return m;
}

// Everything comes from what the device already has: the account state, the
// app registry and the cloud connection list the app pages cached, the capsule
// queue, the SD copy of the Today overview, 阅读统计. No network.
void MeActivity::load() {
  meui::Data& d = data_;
  d = meui::Data{};
  char line[64];

  // The BoBo account; its avatar is cached by the cloud check-in.
  const auto bobo = bobocloud::status();
  d.name = !bobo.bound ? tr(STR_BOBO_NOT_SIGNED_IN) : bobo.ownerName.empty() ? tr(STR_BOBO_ACCOUNT) : bobo.ownerName;
  d.account = !bobo.bound          ? tr(STR_BOBO_SCAN_HINT)
              : bobo.lastCheckinOk ? tr(STR_ME_ACCOUNT_SYNCED)
                                   : tr(STR_BOBO_ACCOUNT);

  // 我的 AI: the service and its state; the apps the AI can use.
  d.aiLabel = tr(STR_ME4_MY_AI);
  d.assistant.title = tr(STR_ME4_ASSISTANT);
  d.assistant.value = assistantValue(bobo.bound);
  d.abilities.title = tr(STR_ME4_ABILITIES);
  const std::vector<aiabilities::App> apps = aiabilities::apps();
  d.abilities.value = aiabilities::summary(apps);
  for (const aiabilities::App& app : apps)
    if (app.ready && d.abilityKeyCount < meui::kMaxAbilityKeys)
      appicon::firstChar(app.name.c_str(), d.abilityKeys[d.abilityKeyCount++]);

  // BoBo 记下的: the capsules waiting for upload; the journal and memory
  // live in BoBo Cloud, their pages show them.
  d.keptLabel = tr(STR_ME4_KEPT);
  d.records[0].title = tr(STR_APP_INBOX);
  if (const int pending = voice::capsule::pendingCount(); pending > 0) {
    snprintf(line, sizeof(line), tr(STR_ME_CAPSULE_PENDING_FMT), pending);
    d.records[0].value = line;
  } else {
    d.records[0].value = tr(STR_ME_CAPSULE_HINT);
  }
  d.records[1].title = tr(STR_APP_JOURNAL);
  d.records[1].value = tr(STR_ME_JOURNAL_HINT);
  d.records[2].title = tr(STR_APP_MEMORY);
  d.records[2].value = tr(STR_ME_MEMORY_HINT);

  // 今天: capsules and focus from the Today overview's SD copy, reading from
  // 阅读统计 (the signed-in account on this device), with this week, the
  // total and the streak on the line under them.
  d.todayLabel = tr(STR_ME4_TODAY);
  planner::Today today;
  const bool cached = planner::loadToday(today);
  setStat(d, 0, cached && today.capsulesToday >= 0, today.capsulesToday, tr(STR_ME4_UNIT_CAPSULES),
          tr(STR_ME4_STAT_CAPSULES));
  setMinutes(d, 1, cached && today.focusStats.valid, today.focusStats.minutes, tr(STR_ME4_STAT_FOCUS));
  const readingstats::Summary reading = readingstats::summary();
  setMinutes(d, 2, reading.signedIn && reading.clockValid, static_cast<int>(reading.today / 60),
             tr(STR_ME4_STAT_READING));
  d.readingTitle = tr(STR_RSTAT_APP_NAME);
  if (reading.signedIn) {
    char summary[128];
    snprintf(summary, sizeof(summary), tr(STR_RSTAT_ME_LINE_FMT), readingstats::durationShort(reading.week).c_str(),
             readingstats::durationShort(reading.total).c_str(), reading.streak);
    d.readingValue = summary;
  } else {
    d.readingValue = tr(STR_RSTAT_ME_SIGNED_OUT);
  }

  // The one way into 设置; its line says how the device is connected.
  d.settingsTitle = tr(STR_SET3_TITLE);
  d.settingsStatus = connectionStatus();

  // Spec plate: panel size, firmware version and build.
  char plate[64];
  snprintf(plate, sizeof(plate), "BoBo %s \xC2\xB7 %s (%d)", ui::pick("3.97", "4.7"), bobocloud::firmwareVersion(),
           bobocloud::firmwareBuild());
  d.plate = plate;

  layout_ = meui::layout(metrics());
}

void MeActivity::openChild(std::unique_ptr<Activity> page) {
  if (!page) {
    LOG_ERR("ME", "OOM: page");
    return;
  }
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    RenderLock stateLock;  // result handlers run unlocked; render() reads data_ and layout_
    load();
    requestUpdate();
  });
}

void MeActivity::openApp(const char* id) {
  if (const apps::AppInfo* app = apps::registry().find(id))
    openChild(apps::makeAppActivity(*app, renderer, mappedInput));
}

void MeActivity::open(const int item) {
  switch (item) {
    case meui::kProfile:
      openChild(makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput));
      return;
    case meui::kAssistant:
      openChild(makeUniqueNoThrow<AiSettingsActivity>(renderer, mappedInput));
      return;
    case meui::kAbilities:
      openChild(makeUniqueNoThrow<AiAbilitiesActivity>(renderer, mappedInput));
      return;
    case meui::kCapsules:
      openApp("capsules");
      return;
    case meui::kJournal:
      openApp("journal");
      return;
    case meui::kMemory:
      openApp("memory");
      return;
    case meui::kReading:
      openApp("readingstats");
      return;
    case meui::kSettings:
      openChild(makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingPage::Root));
      return;
    default:
      return;
  }
}

void MeActivity::loop() {
  RenderLock stateLock;
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (MainTabBarHelper::handleTouch(x, y, renderer, MainTab::Me)) return;
    for (int i = 0; i < meui::kItemCount; ++i) {
      if (!layout_.items[i].contains(x, y)) continue;
      selected_ = i;
      open(i);
      return;
    }
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    activityManager.goHome();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    open(selected_);
    return;
  }
  navigator_.onNext([this] {
    selected_ = (selected_ + 1) % meui::kItemCount;
    requestUpdate();
  });
  navigator_.onPrevious([this] {
    selected_ = (selected_ + meui::kItemCount - 1) % meui::kItemCount;
    requestUpdate();
  });
}

void MeActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& theme = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, theme.topPadding, renderer.getScreenWidth(), theme.headerHeight}, tr(STR_TAB_ME),
                 nullptr, false);
  meui::draw(renderer, layout_, data_, mappedInput.hasTouch() ? -1 : selected_);
  MainTabBarHelper::drawBottomBar(renderer, MainTab::Me);
  if constexpr (buttonui::kEnabled) {
    const auto labels = mappedInput.mapLabels(tr(STR_BH_BACK), tr(STR_OPEN), tr(STR_BH_PREV), tr(STR_BH_NEXT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
