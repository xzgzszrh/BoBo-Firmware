#include "KOReaderSyncNowActivity.h"

#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>
#include <ctime>
#include <utility>

#include "KOReaderSettingsActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "reading/KOReaderSyncRules.h"
#include <bobo/time.h>
namespace {
// How long the done message stays before the screen closes by itself.
constexpr uint32_t kFinishedMs = 1200;

std::string chapterText(const int chapter, const float percent) {
  char line[48];
  snprintf(line, sizeof(line), tr(STR_KOSYNC_CHAPTER_FMT), chapter, static_cast<int>(percent * 100.0f + 0.5f));
  return line;
}

// "来自 Kindle · 11-06 14:32"
std::string sourceText(const KOReaderProgress& remote) {
  std::string text;
  if (!remote.device.empty()) {
    char line[64];
    snprintf(line, sizeof(line), tr(STR_KOSYNC_FROM_FMT), remote.device.c_str());
    text = line;
  }
  if (remote.timestamp) {
    const time_t t = static_cast<time_t>(remote.timestamp);
    struct tm local {};
    localtime_r(&t, &local);
    char when[16];
    strftime(when, sizeof(when), "%m-%d %H:%M", &local);
    if (!text.empty()) text += " · ";
    text += when;
  }
  return text;
}

kosync::Place placeOf(const kosync::Position& p) {
  return {p.spine, p.offset.has_value(), p.offset.value_or(0), p.percent};
}
}  // namespace

KOReaderSyncNowActivity::KOReaderSyncNowActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                 std::string bookPath)
    : KOReaderListActivity("KOReaderSyncNow", renderer, mappedInput), path_(std::move(bookPath)) {}

void KOReaderSyncNowActivity::onEnter() {
  UiListActivity::onEnter();
  begin();
}

void KOReaderSyncNowActivity::onExit() {
  wifi_.release();
  Activity::onExit();
}

void KOReaderSyncNowActivity::begin() {
  if (kosync::hasCredentials())
    connect();
  else
    phase_ = Phase::NoAccount;
  refreshRows();
}

void KOReaderSyncNowActivity::connect() {
  const auto state = wifi_.begin();
  if (state == KOReaderWifiWait::State::Ready)
    fetch();
  else
    phase_ = state == KOReaderWifiWait::State::Unavailable ? Phase::NoWifi : Phase::Wifi;
}

void KOReaderSyncNowActivity::fetch() {
  request_ = kosync::start(kosync::Request::Compare, path_);
  phase_ = request_ ? Phase::Fetching : Phase::NoAccount;
}

void KOReaderSyncNowActivity::upload() {
  request_ = kosync::start(kosync::Request::Push, path_);
  if (!request_) {
    phase_ = Phase::Failed;
    message_ = tr(STR_KOSYNC_RES_NO_ACCOUNT);
    return;
  }
  phase_ = Phase::Uploading;
}

void KOReaderSyncNowActivity::useCloud() {
  if (!kosync::useRemote(path_, compared_)) {
    phase_ = Phase::Failed;
    message_ = tr(STR_KOSYNC_CANNOT_PLACE);
    return;
  }
  applied_ = true;
  phase_ = Phase::Finished;
  message_ = tr(STR_KOSYNC_APPLIED);
  finishAt_ = bobo::time::millis() + kFinishedMs;
}

void KOReaderSyncNowActivity::loop() {
  UiListActivity::loop();
  switch (phase_) {
    case Phase::Wifi: {
      const auto state = wifi_.poll();
      if (state == KOReaderWifiWait::State::Ready) {
        fetch();
        refreshRows();
      } else if (state == KOReaderWifiWait::State::Unavailable) {
        phase_ = Phase::NoWifi;
        refreshRows();
      }
      return;
    }
    case Phase::Fetching:
      if (!kosync::report(request_, compared_)) return;
      if (compared_.result == kosync::Result::Ok || compared_.result == kosync::Result::NotFound) {
        phase_ = Phase::Compared;
      } else {
        phase_ = Phase::Failed;
        message_ = koreaderResultText(static_cast<uint8_t>(compared_.result));
      }
      refreshRows();
      return;
    case Phase::Uploading:
      if (!kosync::report(request_, report_)) return;
      if (report_.result == kosync::Result::Ok) {
        phase_ = Phase::Finished;
        message_ = tr(STR_KOSYNC_UPLOADED);
        finishAt_ = bobo::time::millis() + kFinishedMs;
      } else {
        phase_ = Phase::Failed;
        message_ = koreaderResultText(static_cast<uint8_t>(report_.result));
      }
      refreshRows();
      return;
    case Phase::Finished:
      if (static_cast<int32_t>(bobo::time::millis() - finishAt_) >= 0) leave();
      return;
    default:
      return;
  }
}

void KOReaderSyncNowActivity::leave() {
  if (applied_) {
    ProgressChangeResult moved;
    moved.spineIndex = compared_.remoteAt.spine;
    moved.percentage = compared_.remote.percentage;
    moved.hasVisibleTextOffset = compared_.remoteAt.offset.has_value();
    moved.visibleTextOffset = compared_.remoteAt.offset.value_or(0);
    moved.hasSavedProgress = true;
    setResult(ActivityResult{moved});
  } else {
    ActivityResult cancelled;
    cancelled.isCancelled = true;
    setResult(std::move(cancelled));
  }
  finish();
}

const char* KOReaderSyncNowActivity::headerTitle() const { return tr(STR_KOSYNC_SYNC_NOW); }

void KOReaderSyncNowActivity::fillRows() {
  const auto statusRow = [this](const char* label) {
    Row row;
    row.kind = Status;
    row.label = label ? label : "";
    addRow(std::move(row));
  };
  const auto actionRow = [this](const uint8_t kind, const char* label, const char* heading = nullptr) {
    Row row;
    row.kind = kind;
    row.label = label;
    row.heading = heading;
    addRow(std::move(row));
  };

  switch (phase_) {
    case Phase::NoAccount:
      statusRow(tr(STR_KOSYNC_RES_NO_ACCOUNT));
      actionRow(OpenSettings, tr(STR_KOSYNC_OPEN_SETTINGS));
      actionRow(Close, tr(STR_CANCEL));
      return;
    case Phase::Wifi:
      statusRow(tr(STR_KOSYNC_WIFI_CONNECTING));
      actionRow(Close, tr(STR_CANCEL));
      return;
    case Phase::NoWifi:
      statusRow(tr(STR_KOSYNC_WIFI_NONE));
      actionRow(PickWifi, tr(STR_KOSYNC_WIFI_PICK));
      actionRow(Close, tr(STR_CANCEL));
      return;
    case Phase::Fetching:
      statusRow(tr(STR_KOSYNC_FETCHING));
      return;
    case Phase::Uploading:
      statusRow(tr(STR_KOSYNC_UPLOADING));
      return;
    case Phase::Finished:
      statusRow(message_);
      return;
    case Phase::Failed:
      statusRow(message_);
      actionRow(Close, tr(STR_CANCEL));
      return;
    case Phase::Compared:
      break;
  }

  const kosync::Report& c = compared_;
  Row local;
  local.kind = Local;
  local.heading = tr(STR_KOSYNC_LOCAL);
  local.label = c.hasLocal ? chapterText(c.localChapter, c.local.percent) : tr(STR_KOSYNC_NO_LOCAL);
  local.enabled = false;
  addRow(std::move(local));

  Row cloud;
  cloud.kind = Cloud;
  cloud.heading = tr(STR_KOSYNC_CLOUD);
  cloud.enabled = false;
  if (!c.hasRemote) {
    cloud.label = tr(STR_KOSYNC_RES_NOT_FOUND);
  } else if (!c.remoteMapped) {
    cloud.label = std::to_string(static_cast<int>(c.remote.percentage * 100.0f + 0.5f)) + "%";
    cloud.subtitle = tr(STR_KOSYNC_CANNOT_PLACE);
  } else {
    cloud.label = chapterText(c.remoteChapter, c.remote.percentage);
    cloud.subtitle = c.hasLocal && kosync::samePlace(placeOf(c.local), placeOf(c.remoteAt)) ? tr(STR_KOSYNC_SAME)
                                                                                             : sourceText(c.remote);
  }
  addRow(std::move(cloud));

  const char* heading = tr(STR_KOSYNC_ACTIONS);
  if (c.hasLocal) {
    actionRow(Upload, tr(STR_KOSYNC_UPLOAD_LOCAL), heading);
    heading = nullptr;
  }
  if (c.hasRemote && c.remoteMapped) {
    actionRow(UseCloud, tr(STR_KOSYNC_USE_CLOUD), heading);
    heading = nullptr;
  }
  actionRow(Close, tr(STR_CANCEL), heading);
}

void KOReaderSyncNowActivity::activateIndex(const int index) {
  app.clearTapFlash();
  const Row* row = rowAt(index);
  if (!row) return;
  switch (row->kind) {
    case Upload:
      upload();
      refreshRows();
      return;
    case UseCloud:
      useCloud();
      refreshRows();
      return;
    case PickWifi: {
      auto picker = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
      if (!picker) {
        LOG_ERR("KOS", "OOM: Wi-Fi picker");
        return;
      }
      startActivityForResult(std::move(picker), [this](const ActivityResult&) {
        connect();
        refreshRows();
      });
      return;
    }
    case OpenSettings: {
      auto settings = makeUniqueNoThrow<KOReaderSettingsActivity>(renderer, mappedInput);
      if (!settings) {
        LOG_ERR("KOS", "OOM: settings");
        return;
      }
      startActivityForResult(std::move(settings), [this](const ActivityResult&) { begin(); });
      return;
    }
    case Close:
      leave();
      return;
    default:
      return;
  }
}

void KOReaderSyncNowActivity::onBackButton() {
  if (phase_ == Phase::Fetching || phase_ == Phase::Uploading) return;
  leave();
}
