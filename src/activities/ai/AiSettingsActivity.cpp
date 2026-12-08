#include "AiSettingsActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <new>
#include <utility>

#include "AiAssistantActivity.h"
#include "AiVoiceSelectActivity.h"
#include "CrossPointSettings.h"
#include "activities/RenderLock.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "ai/AiVoices.h"
#include "ai/VoiceAssistant.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "network/BoBoCloud.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace fui = freeink::ui;
namespace {
std::atomic_flag querying = ATOMIC_FLAG_INIT;  // at most one TLS task, even after leaving the page
// How long the "Xiaozhi mode uses no BoBo memory" toast stays over the list.
constexpr uint32_t kSwitchNoticeMs = 3000;

uint8_t capabilities(const bobocloud::AiService& s) {
  return (s.voices ? voice::kCapVoices : 0) | (s.webSearch ? voice::kCapWebSearch : 0) |
         (s.tools ? voice::kCapTools : 0);
}
}  // namespace

// Worker and requesting page share only this result. No pointers to an Activity
// on the worker stack, no global balance/catalog for a subsequent user to see.
struct AiSettingsActivity::Query {
  voice::settings::AccountScope scope;
  std::atomic<int> status{0};  // pending; nonzero publishes the immutable result
  bobocloud::AiAccount account;

  static void run(void* arg) {
    {
      std::unique_ptr<std::shared_ptr<Query>> hold(static_cast<std::shared_ptr<Query>*>(arg));
      Query& q = **hold;
      q.status = q.scope.generation == bobocloud::ownerEpoch() ? bobocloud::aiAccount(q.account) : -1;
    }  // vTaskDelete does not unwind C++ locals.
    querying.clear();
    bobo::os::task_exit();
  }
};

AiSettingsActivity::AiSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Page page)
    : UiListActivity("AiSettings", renderer, mappedInput), page_(page) {}

void AiSettingsActivity::readAccount() {
  const auto generation = bobocloud::ownerEpoch();
  const auto status = bobocloud::status();  // NVS/cache only
  RenderLock lock;
  bound_ = status.bound;
  scope_ = {bound_ ? status.ownerId : "", generation};
  if (query_ && !query_->scope.accepts(scope_)) query_.reset();
}

void AiSettingsActivity::onEnter() {
  UiListActivity::onEnter();
  if (page_ == Page::BoBo) readAccount();
  rebuildRows();
}

void AiSettingsActivity::loop() {
  const uint32_t noticeAt = noticeAt_.load();
  if (noticeAt != 0 && bobo::time::millis() - noticeAt >= kSwitchNoticeMs) {
    noticeAt_ = 0;
    requestUpdate();  // the list again, without the toast
  }
  if (page_ == Page::BoBo) {
    if (scope_.generation != bobocloud::ownerEpoch()) {
      readAccount();
      rebuildRows();
      return;  // don't dispatch a tap on a stale account row
    }
    if (query_ && query_->status.load() != shownStatus_) {
      rebuildRows();
      return;
    }
  }
  UiListActivity::loop();
}

void AiSettingsActivity::refresh() {
  if (page_ != Page::BoBo || scope_.owner.empty() || scope_.generation != bobocloud::ownerEpoch() ||
      (query_ && !query_->status.load()))
    return;
  query_ = std::make_shared<Query>();
  query_->scope = scope_;
  if (querying.test_and_set()) {
    query_->status = -1;
  } else {
    auto* handle = new (std::nothrow) std::shared_ptr<Query>(query_);
    if (!handle || !bobo::os::spawn({"AiAccount", 12288, 1, bobo::os::Core::Background}, Query::run, handle)) {
      delete handle;
      querying.clear();
      query_->status = -1;
    }
  }
  rebuildRows();
}

const char* AiSettingsActivity::headerTitle() const {
  if (page_ == Page::BoBo) return tr(STR_AI_BOBO_PROFILE);
  if (page_ == Page::Xiaozhi) return tr(STR_AI_XZ_PROFILE);
  return tr(STR_AI_ASSISTANT);
}

void AiSettingsActivity::addConsentRows(const agent::ConsentView& reading, const agent::ConsentView& memory) {
  const char* group = tr(STR_AI_PRIVACY_GROUP);
  if (!reading.owner) {
    rows_.push_back({Action::Info, tr(STR_AI_CONSENT_NEEDS_ACCOUNT), "", "", group, 0, false});
    return;
  }
  Row r{Action::ConsentReading, tr(STR_AI_CONSENT_READING),
        reading.pending ? tr(STR_AI_CONSENT_PENDING) : tr(STR_AI_CONSENT_READING_HINT), "", group, 0, true};
  r.checked = reading.granted;
  rows_.push_back(r);
  // Viewable: exactly what the next BoBo chat would carry (nothing while off).
  if (reading.granted) rows_.push_back({Action::Info, tr(STR_AI_CONSENT_PREVIEW), habitPreview_, "", nullptr, 0, true});
  Row m{Action::ConsentMemory, tr(STR_AI_CONSENT_MEMORY),
        memory.pending ? tr(STR_AI_CONSENT_PENDING) : tr(STR_AI_CONSENT_MEMORY_HINT), "", nullptr, 0, true};
  m.checked = memory.granted;
  rows_.push_back(m);
  rows_.push_back({Action::ConsentClear, tr(STR_AI_CONSENT_CLEAR), tr(STR_AI_CONSENT_CLEAR_HINT), "", nullptr, 0,
                   reading.granted || memory.granted || reading.asked || memory.asked});
}

void AiSettingsActivity::rebuildRows() {
  // A2: read before the render lock (the first read of the consent book touches the card).
  agent::ConsentView reading, memory;
  if (page_ == Page::BoBo) {
    reading = agent::consent(agent::Purpose::ReadingHabits);
    memory = agent::consent(agent::Purpose::Memory);
    agent::Habit habit;
    habitPreview_ = tr(STR_AI_HABIT_PREVIEW_NONE);
    if (reading.granted && agent::previewHabit(habit) == agent::Omit::None) {
      char text[96];
      snprintf(text, sizeof(text), tr(STR_AI_HABIT_PREVIEW_FMT), static_cast<unsigned>(habit.todayMinutes),
               static_cast<unsigned>(habit.weekMinutes), static_cast<unsigned>(habit.streakDays));
      habitPreview_ = text;
    }
  }
  RenderLock lock;
  closeRouting();  // Published touch targets referred to the old row indices.
  rows_.clear();
  const auto add = [&](Action action, const char* label, const char* subtitle = "", const char* value = "",
                       const char* heading = nullptr, int arg = 0, bool enabled = true) {
    rows_.push_back({action, label, subtitle, value, heading, arg, enabled});
  };
  if (page_ == Page::Providers) {
    using Route = voice::Route;
    const auto active = static_cast<Route>(SETTINGS.aiVoiceRoute);
    const bool canStart = active == Route::Xiaozhi || active == Route::Cloud;
    add(Action::Start, tr(STR_AI_TRY), canStart ? "" : tr(STR_AI_TRY_OFF_HINT), "", nullptr, 0, canStart);
    const auto enable = [&](Route r, const char* label, const char* hint, const char* heading = nullptr) {
      add(Action::Enable, label, hint, active == r ? tr(STR_AI_IN_USE) : "", heading, static_cast<int>(r));
    };
    enable(Route::Off, tr(STR_AI_SERVICE_OFF), "", tr(STR_AI_ACTIVE_PROVIDER));
    enable(Route::Xiaozhi, tr(STR_AI_ROUTE_XIAOZHI), tr(STR_AI_XIAOZHI_HINT));
    enable(Route::Cloud, tr(STR_GUIDE_AI_BOBO), tr(STR_GUIDE_AI_BOBO_HINT));
    add(Action::Configure, tr(STR_AI_XZ_PROFILE), "", "", tr(STR_AI_PROFILE_GROUP), static_cast<int>(Page::Xiaozhi));
    add(Action::Configure, tr(STR_AI_BOBO_PROFILE), "", "", nullptr, static_cast<int>(Page::BoBo));
    add(Action::Barge, tr(STR_AI_BARGE_IN), tr(STR_AI_BARGE_IN_HINT), "", tr(STR_AI_SHARED_GROUP));
  } else if (page_ == Page::Xiaozhi) {
    add(Action::Info, tr(STR_AI_XZ_BINDING), tr(STR_AI_XZ_BINDING_HINT));
    add(Action::Info, tr(STR_AI_XZ_CHARACTER), tr(STR_AI_XZ_CHARACTER_HINT));
    // BoBo's conversation memory and reading habits never
    // ride a Xiaozhi chat (VoiceAssistant attaches agent context to Route::Cloud only).
    add(Action::Info, tr(STR_AI_XZ_MEMORY), tr(STR_AI_XZ_MEMORY_NOTE));
  } else {
    shownStatus_ = query_ ? query_->status.load() : 0;
    const bool ready = query_ && query_->scope.accepts(scope_) && shownStatus_ == 200;
    const auto* saved = voice::selectedService();
    const char* name = SETTINGS.aiServiceName[0] ? SETTINGS.aiServiceName
                       : !SETTINGS.aiService[0]  ? tr(STR_AI_ROUTE_STEPFUN)
                                                 : saved;
    const bobocloud::AiService* listed = nullptr;
    if (ready)
      for (const auto& s : query_->account.services)
        if (s.slug == saved) listed = &s;
    add(Action::Info, name, ready && !listed ? tr(STR_AI_SERVICE_GONE) : "", "", tr(STR_AI_SERVICES));
    // Observing the catalog never selects a service, changes a voice or starts a session.
    if (ready) {
      int i = 0;
      for (const auto& s : query_->account.services) {
        add(Action::Service, s.name.c_str(), "", s.slug == saved ? tr(STR_SELECTED) : "", nullptr, i++);
      }
    }
    if (voice::selectedServiceHas(voice::kCapVoices)) {
      add(Action::Voice, tr(STR_AI_VOICE), listed && !listed->voiceList.empty() ? "" : tr(STR_AI_VOICE_REFRESH_HINT),
          SETTINGS.aiVoiceName[0] ? SETTINGS.aiVoiceName : tr(STR_AI_VOICE_DEFAULT));
    }
    if (voice::selectedServiceHas(voice::kCapWebSearch))
      add(Action::Search, tr(STR_AI_WEB_SEARCH), tr(STR_AI_WEB_SEARCH_HINT));
    const char* balance = ready ? query_->account.balance.c_str() : "";
    add(Action::Info, tr(STR_AI_BALANCE), tr(STR_AI_BALANCE_HINT), balance, tr(STR_AI_ACCOUNT_GROUP));
    if (!bound_) {
      add(Action::SignIn, tr(STR_BOBO_SIGN_IN));
    } else {
      const char* hint = scope_.owner.empty() ? tr(STR_AI_OWNER_UNKNOWN)
                         : !query_ || ready   ? ""
                         : shownStatus_ == 0  ? tr(STR_AI_SERVICES_LOADING)
                                              : tr(STR_AI_SERVICES_FAILED);
      add(Action::Refresh, tr(STR_AI_FETCH_PROFILE), hint, "", nullptr, 0,
          !scope_.owner.empty() && (!query_ || shownStatus_ != 0));
    }
  }
  if (page_ == Page::BoBo) addConsentRows(reading, memory);
  items_.assign(rows_.size(), fui::ListItem{});
  for (size_t i = 0; i < rows_.size(); ++i) {
    const Row& row = rows_[i];
    auto& item = items_[i];
    item.label = row.label.c_str();
    item.subtitle = row.subtitle.empty() ? nullptr : row.subtitle.c_str();
    item.value = row.value.empty() ? nullptr : row.value.c_str();
    item.sectionHeading = row.heading;
    item.toggle = row.action == Action::Barge || row.action == Action::Search ||
                  row.action == Action::ConsentReading || row.action == Action::ConsentMemory;
    item.toggleChecked = row.checked || (row.action == Action::Barge && SETTINGS.aiBargeIn != 0) ||
                         (row.action == Action::Search && SETTINGS.aiWebSearch != 0);
    item.actionValue = static_cast<int16_t>(i);
    item.enabled = row.enabled;
  }
  requestUpdate();
}

void AiSettingsActivity::openVoicePicker() {
  std::vector<bobocloud::AiVoice> options;
  if (query_ && shownStatus_ == 200 && query_->scope.accepts(scope_)) {
    for (const auto& s : query_->account.services) {
      if (s.slug == voice::selectedService()) {
        options = s.voiceList;
        break;
      }
    }
  }
  startActivityForResult(std::make_unique<AiVoiceSelectActivity>(renderer, mappedInput, voice::selectedService(),
                                                                 scope_, std::move(options)),
                         [this](const ActivityResult&) {
                           readAccount();
                           rebuildRows();
                         });
}

void AiSettingsActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index < 0 || index >= listCount() || !rows_[index].enabled) return;
  if (page_ == Page::BoBo && scope_.generation != bobocloud::ownerEpoch()) {
    readAccount();
    rebuildRows();
    return;
  }
  const auto action = rows_[index].action;
  const int arg = rows_[index].arg;
  switch (action) {
    case Action::Info:
      return;
    case Action::Start:
      if (SETTINGS.aiVoiceRoute != 1 && SETTINGS.aiVoiceRoute != 2) return;
      startActivityForResult(std::make_unique<AiAssistantActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) { rebuildRows(); });
      return;
    case Action::Configure:
      startActivityForResult(std::make_unique<AiSettingsActivity>(renderer, mappedInput, static_cast<Page>(arg)),
                             [this](const ActivityResult&) { rebuildRows(); });
      return;
    case Action::Enable:
      if (!voice::settings::chooseProvider(SETTINGS.aiVoiceRoute, arg)) return;
      // Switching to Xiaozhi says once that BoBo's memory/reading habits stay out.
      if (static_cast<voice::Route>(arg) == voice::Route::Xiaozhi) noticeAt_ = std::max<uint32_t>(1, bobo::time::millis());
      break;
    case Action::SignIn:
      startActivityForResult(std::make_unique<BoBoAccountActivity>(renderer, mappedInput),
                             [this](const ActivityResult&) {
                               readAccount();
                               rebuildRows();
                             });
      return;
    case Action::Refresh:
      refresh();
      return;
    case Action::Voice:
      openVoicePicker();
      return;
    case Action::ConsentReading:
      // Answering here also answers the one-time question.
      agent::answerHabits(!agent::consent(agent::Purpose::ReadingHabits).granted);
      rebuildRows();
      return;
    case Action::ConsentMemory:
      agent::setConsent(agent::Purpose::Memory, !agent::consent(agent::Purpose::Memory).granted);
      rebuildRows();
      return;
    case Action::ConsentClear:
      agent::clearConsent();
      rebuildRows();
      return;
    case Action::Barge:
      SETTINGS.aiBargeIn = !SETTINGS.aiBargeIn;
      break;
    case Action::Search:
      SETTINGS.aiWebSearch = !SETTINGS.aiWebSearch;
      break;
    case Action::Service: {
      if (!query_ || shownStatus_ != 200 || !query_->scope.accepts(scope_) || arg < 0 ||
          static_cast<size_t>(arg) >= query_->account.services.size())
        return;
      const auto& service = query_->account.services[arg];
      if (!voice::settings::chooseService(SETTINGS, service.slug, service.name, capabilities(service))) return;
      break;
    }
  }
  SETTINGS.saveToFile();
  rebuildRows();
}

void AiSettingsActivity::drawFooter() {
  UiListActivity::drawFooter();
  // The existing toast (GUI.drawPopup, as the Bluetooth/Pomodoro notices) over the
  // finished frame; it displays it, and render()'s own display of the same frame
  // is skipped as unchanged.
  if (noticeAt_.load() != 0) GUI.drawPopup(renderer, tr(STR_AI_XZ_SWITCHED));
}

void AiSettingsActivity::buildScreen(UiScreen& screen) {
  if (page_ == Page::BoBo && scope_.generation != bobocloud::ownerEpoch()) return;
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  fui::ListProps props;
  props.items = items_.data();
  props.count = static_cast<uint16_t>(items_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = ui::pick(8, 10);
  props.labelText = screen.theme().titleText;
  props.labelText.bold = true;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 3;
  props.valueText = screen.theme().smallText;
  props.headerText = screen.theme().smallText;
  props.headerText.bold = true;
  props.rowPaddingY = ui::pick(8, 10);
  props.rowStyles = fui::selectedPlainListRowStyles();
  syncListViewport(screen, props);
  if (mappedInput.hasTouch()) {
    props.selectedIndex = -1;
    activeNav().followPending = false;
  }
  applyThemeListToggles(props, true);
  props.separatorPaint = fui::Paint::none();  // already theme-resolved by syncListViewport
  fui::list(screen.frame(), screen.contentRect(), props);
}
