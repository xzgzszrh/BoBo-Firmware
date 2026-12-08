// OtaUpdateActivity blocking cloud operations and the firmware install. All of
// these run on the loop task via pendingOp, never from render().
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <I18n.h>
#include <Logging.h>

#include <string>
#include <utility>
#include <vector>

#include "OtaUpdateActivity.h"
#include <bobo/time.h>
namespace {
// The page entry re-reports only when the last check-in is older than this, so
// the channel list is fresh without a TLS round trip on every visit.
constexpr uint32_t kCheckinFreshMs = 60 * 1000;
}  // namespace

// --- blocking operations (loop task only) ----------------------------------------

void OtaUpdateActivity::runPendingOp() {
  const Op op = pendingOp;
  pendingOp = Op::None;
  if (op == Op::None) return;
  if (!requireWifi(op)) return;  // resumes from onWifiResult()
  switch (op) {
    case Op::Refresh:
      doRefresh();
      break;
    case Op::CheckUpdate:
      doCheckUpdate();
      break;
    case Op::SetChannel:
      doSetChannel();
      break;
    case Op::LoadChangelog:
      doLoadChangelog();
      break;
    case Op::LoadReleases:
      doLoadReleases();
      break;
    case Op::FetchRelease:
      doFetchRelease();
      break;
    case Op::Install:
      runInstall();
      break;
    case Op::None:
      break;
  }
}

void OtaUpdateActivity::doRefresh() {
  const auto st = bobocloud::status();
  if (!st.lastCheckinOk || bobo::time::millis() - st.lastCheckinMs > kCheckinFreshMs) {
    beginWork(tr(STR_BOBO_CONNECTING));
    // Failure is fine: the list then shows the last known channel/binding.
    bobocloud::checkin("online");
  }
  refreshCloudStatus();
  if (entry == Entry::Update && !entryHandled) {
    // Straight to the update detail; build the list underneath without
    // painting it so Back from a "no update" message lands on it.
    entryHandled = true;
    checkFromEntry = true;
    {
      RenderLock lock(*this);
      rebuildMenuRows();
    }
    pendingOp = Op::CheckUpdate;
    return;
  }
  showList(MENU, menuSelection);
}

void OtaUpdateActivity::doCheckUpdate() {
  const bool fromEntry = checkFromEntry;
  checkFromEntry = false;
  beginWork(tr(STR_CHECKING_UPDATE));
  bobocloud::UpdateInfo info;
  const int found = bobocloud::checkUpdate(info);
  if (found < 0) {
    LOG_ERR("OTA", "Update check failed");
    showMessage(tr(STR_BOBO_FAILED), MENU);
    return;
  }
  if (found == 0) {
    {
      RenderLock lock(*this);
      haveUpdate = false;
      rebuildMenuRows();
    }
    showMessage(tr(STR_NO_UPDATE), MENU);
    return;
  }
  LOG_INF("OTA", "Update available: %s build %d", info.version.c_str(), info.build);
  {
    RenderLock lock(*this);
    update = std::move(info);
    haveUpdate = true;
    detailExits = fromEntry;
    rebuildMenuRows();
  }
  showUpdateDetail(DetailKind::Update, MENU);
}

void OtaUpdateActivity::doSetChannel() {
  beginWork(tr(STR_OTA_SWITCHING_CHANNEL));
  const int result = bobocloud::setChannel(pendingChannel.c_str());
  if (result == 0) {
    showMessage(tr(STR_OTA_CHANNEL_FORBIDDEN), MENU);
    return;
  }
  if (result < 0) {
    showMessage(tr(STR_BOBO_FAILED), MENU);
    return;
  }
  LOG_INF("OTA", "Channel switched to %s", pendingChannel.c_str());
  // The pending update depends on the channel: re-report so the status (and
  // the automatic prompt) follow the new channel.
  bobocloud::checkin("online");
  {
    RenderLock lock(*this);
    haveUpdate = false;
  }
  refreshCloudStatus();
  showList(MENU, menuSelection);
}

void OtaUpdateActivity::doLoadReleases() {
  beginWork(tr(STR_OTA_LOADING_RELEASES));
  std::vector<bobocloud::ReleaseInfo> list;
  std::string currentChannel;
  if (!bobocloud::listReleases(list, currentChannel)) {
    showMessage(tr(STR_BOBO_FAILED), MENU);
    return;
  }
  if (list.empty()) {
    showMessage(tr(STR_OTA_NO_HISTORY), MENU);
    return;
  }
  int installed = 0;
  for (size_t i = 0; i < list.size(); i++) {
    if (list[i].installed) {
      installed = static_cast<int>(i);
      break;
    }
  }
  {
    RenderLock lock(*this);
    releases = std::move(list);
  }
  showList(RELEASES, installed);
}

void OtaUpdateActivity::doFetchRelease() {
  beginWork(tr(STR_OTA_PREPARING));
  bobocloud::UpdateInfo info;
  const int found = bobocloud::fetchRelease(pendingReleaseId, info);
  if (found == 0) {
    showMessage(tr(STR_OTA_RELEASE_UNAVAILABLE), RELEASES);
    return;
  }
  if (found < 0) {
    showMessage(tr(STR_BOBO_FAILED), RELEASES);
    return;
  }
  startInstall(info, true);
}

// --- install ---------------------------------------------------------------------

void OtaUpdateActivity::startInstall(const bobocloud::UpdateInfo& info, const bool explicitRelease) {
  installing = info;
  pendingExplicit = explicitRelease;
  pendingOp = Op::Install;
}

void OtaUpdateActivity::runInstall() {
  LOG_DBG("OTA", "Installing %s build %d, starting download...", installing.version.c_str(), installing.build);
  {
    RenderLock lock(*this);
    lastUpdaterPercentage = UNINITIALIZED_PERCENTAGE;
    failedDetail = nullptr;
    state = UPDATE_IN_PROGRESS;
    closeRouting();
  }
  requestUpdateAndWait();
  const auto res = updater.installUpdate(
      installing, pendingExplicit,
      [](void* ctx) {
        // immediate=true notifies the render task directly. The default deferred path only
        // sets a flag consumed at the end of ActivityManager::loop(), which never runs while
        // installUpdate() blocks this task.
        static_cast<OtaUpdateActivity*>(ctx)->requestUpdate(true);
      },
      this);

  if (res != OtaUpdater::OK) {
    LOG_DBG("OTA", "Update failed: %d", res);
    {
      RenderLock lock(*this);
      failedDetail = res == OtaUpdater::WRONG_DEVICE_ERROR ? tr(STR_FIRMWARE_WRONG_DEVICE) : nullptr;
      state = FAILED;
    }
    requestUpdate();
    return;
  }

  {
    RenderLock lock(*this);
    state = FINISHED;
  }
  requestUpdateAndWait();
  // Hold the completion screen briefly so the user sees it, then restart.
  bobo::time::delay(3000);
  {
    RenderLock lock(*this);
    state = SHUTTING_DOWN;
  }
}
