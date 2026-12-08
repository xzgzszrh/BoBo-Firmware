#pragma once

class GfxRenderer;
class MappedInputManager;
namespace loopdeadline {
class Deadline;
}

// The app-level steps both platform entries run: src/main.cpp (ESP32 setup()/loop()) and bobo-sifli's
// app/bobo_app_sifli.cpp (bobo_app_begin()/bobo_app_tick()). A step that is not hardware belongs HERE, not in one
// entry: a step only one entry calls is a feature the other board silently lacks (2026-12-05: 番茄钟, 恢复出厂,
// 微信读书's install state, the first-boot guide and the book reopened at power-on ran on ESP32 only).
// Board bring-up, the sleep decision and the loop's wait stay in each entry.
namespace bobo::app {

// Right after the card is mounted, before anything opens a file: a pending 恢复出厂状态 / 格式化 SD 卡
// (util/FactoryReset; a format also mends a card that would not mount).
void runPendingCardJobs();

// After the stores are loaded (APP_STATE, SETTINGS, RECENT_BOOKS, I18N, WIFI_STORE): 微信读书's install state and
// account (the shared screens read weread::installed()), the trusted clock and its RTC seed.
void afterStoresLoaded();

// Once, before the first screen: 微信读书's obsolete content.
void beforeFirstScreen();

struct FirstScreen {
  bool wakeRefresh = false;    // Home with a clean (full) first refresh
  bool fastReader = false;     // the reader may open with a fast first refresh
  bool keepFrame = false;      // the reader's page is still on the glass (ESP32 splashless wake)
  bool readerGranted = false;  // ESP32: a deep-sleep wake granted to restore the reader (ReaderWake::DeepSleep)
};

// The first screen when no platform route applies (ESP32: recovery, silent reboots; both: the crash report): the
// first-boot guide, the system-font gate, the book that was open when the device went to sleep or off, else Home.
void routeFirstScreen(MappedInputManager& input, GfxRenderer& renderer, const FirstScreen& f);

// Every loop pass, before the sleep decision: 番茄钟 and 最近应用. True when the device should stay awake a full
// timeout from now (a 番茄钟 phase just ended).
bool tickServices(GfxRenderer& renderer);

// Every loop pass, after the input: media focus comes back after a voice chat or a capsule recording.
void tickMedia();

// Every loop pass, right before activityManager.loop(): capsule uploads, the planner table and the BoBo Cloud check-in
// window (both held while the 微信读书 app has the network), the 画报 sync, the notices and prompts over the page in
// front (apps to install again after the data-folder move, a new release, 超省电模式 refusing a network request, BoBo's
// question about a capsule, a WeRead Skill key from 2.3), the assistant's signals to the pet. The notices wait while
// the website's setup session (WebSetupService) has the device. True when the device should stay awake (a capsule
// question popped up).
bool tickBeforeActivity(GfxRenderer& renderer, MappedInputManager& input);

// Every loop pass, right after activityManager.loop() - not while USB 磁盘 has the card: 微信读书's downloads and
// position sync, 阅读统计 (`userInput`: this pass had input), the app install task, the status caption (a new sync
// caption repaints the page in front - not a book, not during input).
void tickAfterActivity(GfxRenderer& renderer, bool userInput);

// An event-driven loop wait (BOBO_EVENT_LOOP, util/LoopDeadline.h): the status caption's deadlines - its 250 ms poll,
// and the moment a new caption may be shown.
void addCaptionDeadlines(loopdeadline::Deadline& next);

// Every loop pass, after the activity: Wi-Fi on demand - 超省电模式 applied once per change, the radio's own work
// (bobo::net::tick), the lease 微信读书's pages hold in online mode (kept after leaving the app until its closing sync
// ran), the 一直连接 lease while the screen is on (in a book only with 阅读时保持连接).
void tickNetwork();

// The auto-sleep's holds besides the user's own input, for both entries' sleep decision. Holds that are not the
// user's own (a screen or app that keeps the device awake, the website's setup session, a 微信读书 download) postpone
// the auto-sleep only until 60 min after the last input; on USB power they hold as before. Playback (the user
// listens) always holds. `sinceInputMs`: time since the entry's last input (tilt included on ESP32).
struct AwakeHold {
  bool keep = false;        // restart the inactivity timeout now
  bool background = false;  // a background hold is asked for - also past its cap (ESP32 keeps full CPU speed then)
};
AwakeHold awakeHold(unsigned long sinceInputMs);

// ---- sleep: the app's part of a lock or a power-off, around the entry's own lock screen -------------------------
// (ESP32: enterDeepSleep(), every sleep ends the run. SiFli: power_sifli.cpp enterSleep(), the lock keeps RAM and
// the screens under it; a power-off ends the run.)

// Before the lock screen is drawn, with the card mounted and the network up: the volume preference, the audible
// bookmark, which screen the sleep came from, reader-first released, 微信读书 flushes and starts sending a moved
// position, the trusted clock floor persisted (a sleep may end in a power-off). `runEnds`: nothing in RAM survives
// this sleep - the media catalog then lets go of the card for good (it has no way back in the same run).
void beforeLockScreen(bool runEnds);

// After the lock screen is drawn: a capsule recording closes its file, reading stats are saved, a capsule upload
// stops (its file stays and is retried after the wake), 微信读书's position upload gets up to 4 s behind the lock
// screen. The entry turns the radio off after this.
void afterLockScreen();

}  // namespace bobo::app
