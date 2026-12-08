#include "app/SharedApp.h"

#include <HalClock.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <WeReadStore.h>
#include <bobo/input.h>
#include <bobo/net.h>
#include <bobo/time.h>

#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/ai/CapsuleAskNotice.h"
#include "activities/apps/AppsReinstallNoticeActivity.h"
#include "activities/onboarding/Onboarding.h"
#include "activities/reader/WeReadStreamer.h"
#include "activities/settings/PowerSaverPromptActivity.h"
#include "activities/settings/SystemFontActivity.h"
#include "activities/settings/UpdatePromptActivity.h"
#include "activities/weread/WeReadDownloads.h"
#include "activities/weread/WeReadReadingSync.h"
#include "activities/weread/WeReadSession.h"
#include "activities/weread/WeReadSkillCloudActivity.h"
#include "ai/CapsuleQueue.h"
#include "ai/CapsuleRecorder.h"
#include "ai/PlaybackFocus.h"
#include "apps/InstallTaskRunner.h"
#include "apps/RecentApps.h"
#include "apps/WeReadInstall.h"
#include "audio/LocalPlayback.h"
#include "components/SystemActivity.h"
#include "fonts/SystemFont.h"
#include "media/CatalogCard.h"
#include "network/BoBoCloud.h"
#include "pet/PetBridge.h"
#include "planner/PlannerTable.h"
#include "pomodoro/PomodoroService.h"
#include "poster/PosterSync.h"
#include "power/PowerSaver.h"
#include "reading/ReadingStats.h"
#include "services/ReaderNavigation.h"
#include "setup/WebSetupService.h"
#include "util/FactoryReset.h"
#include "util/LoopDeadline.h"
#include "util/PlaybackButtonPrefs.h"

namespace bobo::app {

namespace {
// The status caption (tickAfterActivity; addCaptionDeadlines reads its times for the event loop's wait).
char shownSyncCaption[128] = {}, nextSyncCaption[128] = {};
unsigned long syncCaptionAt = 0, lastSyncInputAt = 0, nextCaptionPoll = 0;
}  // namespace

void runPendingCardJobs() { factory::runPending(); }

void afterStoresLoaded() {
  weread::migrateInstall();
  if (weread::installed()) WeReadReadingSync::accountUpdated();
  // Restore the monotonic clock floor before anything reads time().
  trustedtime::init();
  // The battery-backed RTC knows the time across a power-off (SNTP needs Wi-Fi):
  // poster windows and dated posters work offline from the first sleep.
  if (int64_t rtcNow = 0; halClock.rtcEpoch(rtcNow)) trustedtime::seed(rtcNow);
}

void beforeFirstScreen() {
  if (weread::installed() && !WeReadStore::removeObsoleteContent())
    LOG_ERR("WR", "Obsolete content cleanup incomplete; will retry at boot");
}

void routeFirstScreen(MappedInputManager& input, GfxRenderer& renderer, const FirstScreen& f) {
  if (onboarding::needed()) {
    // A new device, or the first start after an update whose guide shows something
    // new: the guide first, also over a book that was open (it comes back later).
    onboarding::start();
  } else if (sysfont::gateNeeded()) {
    // The system reading font is missing or damaged on the SD card: its download /
    // offline-install screen first (the UI itself runs on the built-in base font).
    SystemFontActivity::openGate(renderer, input);
  } else if (f.readerGranted) {
    if (input.isPressed(MappedInputManager::Button::Back) ||
        activityManager.restoreReader(bobo::svc::ReaderWake::DeepSleep) != bobo::svc::Result::Ok)
      activityManager.goHome(f.wakeRefresh);
  } else if (APP_STATE.openEpubPath.empty() || !APP_STATE.lastSleepFromReader ||
             input.isPressed(MappedInputManager::Button::Back) || APP_STATE.readerActivityLoadCount > 0) {
    // Boot to home screen if no book is open, last sleep was not from reader, back button is held, or reader activity
    // crashed (indicated by readerActivityLoadCount > 0)
    activityManager.goHome(f.wakeRefresh);
  } else {
    // Clear app state to avoid getting into a boot loop if the epub doesn't load
    const auto path = APP_STATE.openEpubPath;
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    bobo::net::readerBusyFor(15000);  // reader-first: the boot check-in waits for the book
    activityManager.goToReader(path, f.fastReader,
                               f.keepFrame ? ActivityManager::ReaderEntry::KeepFrame : ActivityManager::ReaderEntry::Open);
  }
}

bool tickServices(GfxRenderer& renderer) {
  const bool keepAwake = pomodoro::service(renderer);
  apps::recent::tick();
  return keepAwake;
}

void tickMedia() { voice::playbackFocus::tick(); }

AwakeHold awakeHold(const unsigned long sinceInputMs) {
  // a screen or app that never lets go, a transfer: past this the sleep timeout runs (USB power and playback exempt)
  constexpr unsigned long kBackgroundHoldMaxMs = 60UL * 60 * 1000;
  AwakeHold hold;
  const bool mediaPlaying = bobo::audio::playback::state().phase == bobo::svc::PlaybackPhase::Playing;
  hold.background = activityManager.preventAutoSleep() || WebSetupService::busy() || WeReadStreamer::downloading();
  const bool backgroundHoldAllowed = sinceInputMs < kBackgroundHoldMaxMs || bobo::input::isUsbConnected();
  hold.keep = mediaPlaying || (hold.background && backgroundHoldAllowed);
  return hold;
}

void beforeLockScreen(const bool runEnds) {
  if (runEnds) media::catalog::stopCardUse();
  if (!playbackButtonPrefs::flush()) LOG_ERR("SLP", "Volume preference not saved before sleep");
  // Drop output and save the audible bookmark while the SD filesystem is still mounted.
  if (bobo::audio::playback::saveForSleep() != bobo::svc::Result::Ok)
    LOG_ERR("SLP", "Media bookmark could not be saved");
  APP_STATE.lastSleepFromReader = !activityManager.hasReaderContinuation() && activityManager.isReaderActivity();
  bobo::net::readerDone();  // reader-first: the lock's upload must not wait for a layout window
  if (weread::installed()) WeReadReadingSync::beforeSleep();  // weread: flush, and start sending a moved position
  // Sleep may end in a power-off (battery death, latch); persist the clock
  // floor now so a later cold boot resumes from it.
  trustedtime::note();
}

void afterLockScreen() {
  // A recording in progress closes its SD file before storage sleeps; an
  // interrupted upload keeps its file and is retried after wake.
  voice::capsule::stop();
  readingstats::beforeSleep();
  voice::capsule::cancelUpload();
  if (!voice::capsule::waitIdle(1500)) LOG_ERR("SLP", "capsule recording still saving at sleep");
  if (weread::installed()) WeReadReadingSync::finishBeforeSleep(4000);  // weread: that upload finishes behind the lock screen
}

bool tickBeforeActivity(GfxRenderer& renderer, MappedInputManager& input) {
  bool keepAwake = false;
  // The 微信读书 app has the network to itself; check-ins wait until it closes.
  // Flash-capsule uploads: a new recording goes at once, retries ride the network windows.
  if (!WeReadSession::active()) voice::capsule::tick();
  if (!WeReadSession::active()) planner::tableLoop();
  // The background window: the check-in (统计 / 绑定状态 / 更新提示) brings Wi-Fi up when due,
  // the 画报 pull it asks for and Home's planner refresh share it.
  if (!WeReadSession::active()) bobocloud::tick();
  poster::sync::tick();
  // After the move to the BoBo OS data folder: the apps that have to be installed again.
  if (!WebSetupService::busy()) AppsReinstallNoticeActivity::tick(renderer, input);
  // 后台上报发现新版本 → 在首页 / 主标签页弹出提示（不打断阅读）。
  if (!WebSetupService::busy()) UpdatePromptActivity::tick(renderer, input);
  // 超省电模式 refused a user's network request: 您已开启超省电模式 (临时允许 / 去设置) over the page that asked.
  PowerSaverPromptActivity::tick(renderer, input);
  // A2-2: a new question of BoBo's about a capsule: one light popup on home or a tab (never over a book).
  if (!WebSetupService::busy() && capsuleask::tick(renderer)) keepAwake = true;
  // weread: a Skill key from 2.3 or older must be moved to BoBo Cloud or deleted.
  if (weread::installed() && !WebSetupService::busy()) WeReadSkillCloudActivity::tick(renderer, input);
  // The voice assistant's emotions and completed turns reach the pet whatever
  // page is in front (pet/PetBridge.h); not only while the voice sheet is open.
  pet::pumpAssistantSignals();
  return keepAwake;
}

void tickAfterActivity(GfxRenderer& renderer, const bool userInput) {
  if (weread::installed()) {
    WeReadDownloads::tick();
    WeReadReadingSync::tick(activityManager.isReadingTextVisible(),
                            bobo::input::wasTouchActivity() || bobo::input::wasAnyPressed() || bobo::input::wasAnyReleased(),
                            WeReadSession::active() && activityManager.allowsReadingSync() && !WebSetupService::busy());
  }
  // 阅读统计: the seconds book text is on screen, for the signed-in BoBo account.
  readingstats::tick(activityManager.isReadingTextVisible(), userInput);
  // install_app of the check-in: one app at a time on a worker, then its report; 已安装 / 应用没装上 on
  // home or a tab (never over a book).
  apps::installtask::tick(renderer);
  if (bobo::input::wasTouchActivity() || bobo::input::wasAnyPressed() || bobo::input::wasAnyReleased()) lastSyncInputAt = bobo::time::millis();
  if (bobo::time::millis() - nextCaptionPoll >= 250) {
    nextCaptionPoll = bobo::time::millis();
    nextSyncCaption[0] = 0;
    SystemActivity::text(nextSyncCaption, sizeof(nextSyncCaption));
  }
  if (strcmp(shownSyncCaption, nextSyncCaption) && bobo::time::millis() - syncCaptionAt >= 3000 &&
      bobo::time::millis() - lastSyncInputAt >= 1500 && !WebSetupService::busy()) {
    snprintf(shownSyncCaption, sizeof(shownSyncCaption), "%s", nextSyncCaption);
    syncCaptionAt = bobo::time::millis();
    // Reading picks up the caption on the next page; a status-only update must
    // not run another whole-panel grayscale waveform over stationary text.
    if (!activityManager.isReaderActivity()) activityManager.requestUpdate();
  }
}

void addCaptionDeadlines(loopdeadline::Deadline& next) {
  next.every(static_cast<uint32_t>(nextCaptionPoll), 250);
  if (strcmp(shownSyncCaption, nextSyncCaption)) {
    next.atLater(static_cast<uint32_t>(syncCaptionAt + 3000), static_cast<uint32_t>(lastSyncInputAt + 1500));
  }
}

void tickNetwork() {
  // Wi-Fi on demand (net): leases bring the radio up, it lingers after the last one,
  // then goes down. 微信读书's pages use the network while they are in front (online
  // mode); its reader streams chapters on a lease of its own, so reading does not.
  powersaver::tick();  // 超省电模式 (power/PowerSaver.h): no network, no Bluetooth audio - applied once per change
  bobo::net::tick();
  {
    // Leaving the app keeps the lease until its closing sync has run or been dropped
    // (weread: closingPending()), so that sync never waits for the radio to come back.
    static bobo::net::Lease wereadPages(false);
    const bool inApp = WeReadSession::active();
    const bool pages = weread::installed() && SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE &&
                       (inApp ? !activityManager.isReaderActivity() : WeReadReadingSync::closingPending());
    if (pages && !wereadPages.held())
      wereadPages.connect();
    else if (!pages)
      wereadPages.release();
  }
  {
    // 设置 › 网络 › Wi-Fi 保持连接 › 一直连接: joined while the screen is on, so the AI and
    // the apps find the network up. In the reader only with 阅读时保持连接: opening a book or
    // laying out a chapter needs the internal RAM the driver holds (the AI key is the page's there).
    static bobo::net::Lease keepJoined(false);
    const bool keep = bobo::net::keepJoinedWanted() && (!activityManager.isReaderActivity() || SETTINGS.wifiKeepReading);
    if (keep && !keepJoined.held())
      keepJoined.connect();
    else if (!keep)
      keepJoined.release();
  }
}

}  // namespace bobo::app
