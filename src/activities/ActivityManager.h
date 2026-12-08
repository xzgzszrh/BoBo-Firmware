#pragma once

#include <bobo/os.h>

#include <array>
#include <atomic>
#include <cassert>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "activities/MainTab.h"
#include "poster/LockScreen.h"
#include "util/ScreenshotInfo.h"

namespace bobo::svc {
enum class ReaderWake : uint8_t;
enum class Result : int32_t;
struct ReaderCaller;
}

class ReaderActivity;
class Activity;    // forward declaration
class RenderLock;  // forward declaration

/**
 * ActivityManager
 *
 * This mirrors the same concept of Activity in Android, where an activity represents a single screen of the UI. The
 * manager is responsible for launching activities, and ensuring that only one activity is active at a time.
 *
 * It also provides a stack mechanism to allow activities to launch sub-activities and get back the results when the
 * sub-activity is done. For example, the WebServer activity can launch a WifiSelect activity to let the user choose a
 * wifi network, and get back the selected network when the user is done.
 *
 * Main differences from Android's ActivityManager:
 * - No onPause/onResume, since we don't have a concept of background activities
 * - onActivityResult is implemented via a callback instead of a separate method, for simplicity
 */
class ActivityManager {
  friend class RenderLock;

 protected:
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  std::vector<std::unique_ptr<Activity>> stackActivities;
  std::unique_ptr<Activity> currentActivity;
  const Activity* lastRenderedActivity = nullptr;
  struct DeferredInput {
    // TouchEnd: raw release of a contact that was not a tap (drag, swipe).
    // Swipe: from (x, y) to (ex, ey); its replay is also the contact's TouchEnd.
    enum class Kind : uint8_t { Tap, LongTap, Press, Release, TouchEnd, Swipe } kind;
    int16_t x = 0, y = 0;
    uint8_t button = 0;
    uint32_t heldMs = 0, queuedAt = 0;
    int16_t ex = 0, ey = 0;
  };
  std::array<DeferredInput, 16> inputQueue_{};
  uint8_t inputHead_ = 0, inputCount_ = 0;
  std::atomic<MainTab> pendingMainTab_{MainTab::None};
  uint32_t mainTabQueuedAt_ = 0;
  void captureDeferredInput();
  void dispatchBufferedInput();
  // Opens or closes the 微信读书 session as the app's screens come and go.
  void syncWeReadSession();

  // Dedicated BOOT/AI key. Armed: deciding tap vs local capsule hold.
  // Holding: the capsule page owns the key until it closes.
  enum class VoiceKey : uint8_t { Idle, Armed, Holding };
  VoiceKey voiceKey_ = VoiceKey::Idle;
  uint32_t voiceKeyAt_ = 0;
  bool voiceKeyPetTap_ = false;  // a system tab, Pet itself or the onboarding key demo: the tap is the AI key's
  // A Confirm was injected for the page; drop unread edges after dispatch.
  bool voiceKeyInjected_ = false;
  // This press woke the audio module (held past capsule::kPrewarmMs).
  bool voiceKeyPrewarmed_ = false;
  // Release prewarm if navigation supersedes the queued capsule/chat page.
  bool voiceKeyHandoff_ = false;
  void preemptVoiceKey(bool downEdge);
  // True when the key consumed this frame.
  bool handleVoiceKey();
  void voiceKeyShortPress();

  // The thumb-arc quick menu (activities/util/ArcMenuActivity): its arc swipe from the
  // holding side or Up+Down together opens it over the current screen. True = this frame's input was that.
  bool openArcMenu();
  // What was chosen in it (arcmenu::Item), run once the screen under it is current again.
  void runArcMenuItem(int8_t item);
  // Leaving the arc quick menu (ArcMenuActivity): what was chosen in it (-1: nothing) and whether it put back
  // the pixels it covered (then the screen below keeps its frame and is not repainted).
  struct ArcMenuExit {
    int8_t item = -1;
    bool keepFrame = false;
  };
  ArcMenuExit arcMenuExit() const;

  void exitActivity(const RenderLock& lock);

  // The reader replaces the stack to get the heap, so Back rebuilds the screen
  // the book was opened from: its tab, plus the book's page when that was on top.
  MainTab readerReturnTab_ = MainTab::None;  // a system tab, else the 微信读书 tab below
  WeReadTab readerReturnWeRead_ = WeReadTab::Shelf;
  // The book came from BoBo阅读 (or is a local book with nothing else to return to).
  bool readerReturnBoBo_ = false;
  std::function<std::unique_ptr<Activity>()> readerReturnTop_;
  void rememberReaderReturn();
  const ReaderActivity* grantedReaderOnStack() const;
  bool launchGrantedReader(bool afterReset);
  void closeReaderGrant(bobo::svc::ReaderCaller caller, bool returnHome);
  void (*restartGrantedReader_)() = nullptr;
  // Pushed once the activity replacing the stack has entered.
  std::unique_ptr<Activity> followUpActivity_;
  // The system tab the 微信读书 app was opened from; leaving the app returns there.
  MainTab weReadOrigin_ = MainTab::Apps;
  bool enteredFromReader_ = false;

  // Pending activity to be launched on next loop iteration
  std::unique_ptr<Activity> pendingActivity;
  enum class PendingAction { None, Push, Pop, Replace };
  PendingAction pendingAction = PendingAction::None;

  // Task to render and display the activity
  bobo::os::TaskHandle renderTaskHandle = nullptr;
  static void renderTaskTrampoline(void* param);
  [[noreturn]] virtual void renderTaskLoop();

  // Set by requestUpdateAndWait(); read and cleared by the render task after render completes.
  // Note: only one waiting task is supported at a time
  bobo::os::TaskHandle waitingTaskHandle = nullptr;

  // Mutex to protect rendering operations from race conditions
  // Must only be used via RenderLock
  bobo::os::RecursiveMutexHandle renderingMutex = nullptr;

  // Whether to trigger a render after the current loop()
  // This variable must only be set by the main loop, to avoid race conditions
  std::atomic<bool> requestedUpdate{false};

  // Set by goToSleep(): the lock screen is on the glass and the render task must
  // not touch the panel again before the deep sleep that follows.
  std::atomic<bool> sleeping_{false};

 public:
  explicit ActivityManager(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : renderer(renderer), mappedInput(mappedInput), renderingMutex(bobo::os::rmutex_create()) {
    assert(renderingMutex != nullptr && "Failed to create rendering mutex");
    stackActivities.reserve(10);
  }
  ~ActivityManager() { assert(false); /* should never be called */ };

  // Queried under RenderLock by screens that retain unchanged framebuffer regions.
  bool retainsFrameFor(const Activity* activity) const { return lastRenderedActivity == activity; }
  // The screens' names, the bottom of the stack first and the current one last
  // (dev protocol ui.state).
  std::vector<std::string> stackNames() const;
  void begin();
  void loop();

  // Will replace currentActivity and drop all activities on stack
  void replaceActivity(std::unique_ptr<Activity>&& newActivity);

  // goTo... functions are convenient wrapper for replaceActivity()
  void goToFileTransfer();
  void goToJoinNetwork();  // File Transfer straight into Join Network (post heap-defrag reboot)
  void goToUsbDrive();
  // A settings page by SettingPage value (SettingsActivity.h); 0 or out of range = the root.
  void goToSettings(int page = 0);
  // KeepFrame: a progress message or a restored sleep frame is already on the panel.
  enum class ReaderEntry { Open, LocalLibrary, KeepFrame };
  void showBookOpening(const char* title = nullptr);
  // engine (API 8): the reading engine to prefer for this open (a 打开方式 pick, the engine a
  // 最近阅读 entry remembers; apps::engines::kSystem = the system reader); "" = the format's choice.
  // A book a reading engine takes opens in that app on top of the current screen; the opening
  // message is drawn only once the system reader is chosen.
  void goToReader(std::string path, bool allowFastInitialRefresh = false, ReaderEntry entry = ReaderEntry::Open,
                  const char* title = nullptr, const std::string& engine = "");
  void goToReader(std::string path, const bool allowFastInitialRefresh, const std::string& engine) {
    goToReader(std::move(path), allowFastInitialRefresh, ReaderEntry::Open, nullptr, engine);
  }
  // Trusted boot router only (silent reader target / confirmed deep-sleep wake).
  bobo::svc::Result restoreReader(bobo::svc::ReaderWake wake);
  void setGrantedReaderRestart(void (*restart)()) { restartGrantedReader_ = restart; }
  bool hasReaderContinuation() const;
  void abandonReaderContinuation();  // True power-off: do not issue a wake ticket.
  void revokeReader(bobo::svc::ReaderCaller caller);  // Host loop, before admitting a replacement session.
  void goToSleep(bool fromTimeout = false, bool powerOffWallpaper = false);
  // A lock that keeps RAM (SiFli T2). goToSleep() tears the stack down because an ESP32
  // deep-sleep wake is a reboot; lockKeepingStack() puts the lock screen (SleepActivity) on top instead and lets it
  // draw now, on the caller's task, as goToSleep() does - the screens under it stay as they are (no onExit, nothing
  // reloads), and the render task stays off the panel until the wake. The caller then prepares the device for the
  // lock as enterDeepSleep() does, but turns the radio off with bobo::net::radioOffNow(): bobo::net::halt() is for
  // good (ESP32 reboots after it). wakeFromLock() takes the lock screen off: the screen under it comes back as it
  // was and its first frame is always drawn (P6 - the lock screen went out through the grey paths, which do not
  // update the renderer's last-UI-frame record, so a page that draws as before the lock would be skipped as
  // unchanged). A clean full refresh for that frame is the platform's choice. Defined only with
  // BOBO_LOCK_KEEPS_RAM=1 (SiFli); ESP32 (0) has no definition and no caller.
  void lockKeepingStack(bool fromTimeout = false);
  void wakeFromLock();
  // The lock screen of lockKeepingStack() is up.
  bool lockedKeepingStack() const;
  void goToBoot();
  void goToFullScreenMessage(std::string message, EpdFontFamily::Style style = EpdFontFamily::REGULAR);
  void goToCrashReport();
  void goHome(bool cleanInitialRefresh = false);
  void goToShelf();
  void goToApps();
  void goToMe();
  void goToTasks();
  void goToWeReadAccount();
  void goToMainTab(MainTab tab);
  void goToWeRead(WeReadTab tab);
  // Back from a book: the screen it was opened from.
  void leaveReader();
  // Back from the 微信读书 shelf: the system tab the app was opened from.
  void leaveWeRead();
  // BoBo阅读, the local-books app (also where a local book's reader returns).
  void goToBoBoRead();
  // Button boards: short power-key click opens 团子 (Pet page when BOBO_PET_HOME,
  // else the AI assistant overlay / AI settings).
  void openPetFromPowerKey();

  // This will move current activity to stack instead of deleting it
  void pushActivity(std::unique_ptr<Activity>&& activity);

  // Remove the currentActivity, returning the last one on stack
  // Note: if popActivity() on last activity on the stack, we will goHome()
  void popActivity();

  bool preventAutoSleep() const;
  // goToSleep() has started: a screen's onExit() is for the lock screen, not a
  // step the user took.
  bool sleeping() const { return sleeping_.load(); }
  bool requiresExclusiveStorageLoop() const;
  // Main-loop snapshot before input sampling. No allocations or stack walk.
  bool reservesPlaybackButtons() const;
  bool isReadingTextVisible() const;
  bool allowsReadingSync() const;
  bool isReaderActivity() const;
  // The screen in front was opened while a book was open (in front or under it): its first frame should clear the
  // book's greys (a HALF refresh) rather than draw over them.
  bool enteredFromReader() const { return enteredFromReader_; }
  // The lock screen of the app in front: the current screen's, else that of
  // the nearest screen under it with one (an app's dialog or sub-page).
  LockScreen lockScreen() const;
  // The Today page (HomeActivity) is the visible screen.
  bool isHomeVisible() const;
  // True when an unsolicited system prompt (the new-version popup) may be
  // pushed: no navigation pending, no reader anywhere on the stack, nothing
  // busy, and the visible screen is home or a top-level tab.
  bool canShowSystemPrompt() const;
  // A prompt about the page in front (PowerSaverPromptActivity) may be pushed over it now, the
  // reader included: no navigation pending, not going to sleep, no USB drive session.
  bool canPushPrompt() const {
    return currentActivity && !pendingActivity && pendingAction == PendingAction::None &&
           pendingMainTab_.load() == MainTab::None && !sleeping_.load() &&
           !requiresExclusiveStorageLoop();
  }
  bool handleForcedRefresh();
  bool skipLoopDelay() const;
  ScreenshotInfo getScreenshotInfo() const;

  // If immediate is true, the update will be triggered immediately.
  // Otherwise, it will be deferred until the end of the current loop iteration.
  void requestUpdate(bool immediate = false);

  // Trigger a render and block until it completes.
  // Must NOT be called from the render task or while holding a RenderLock.
  void requestUpdateAndWait();
};

extern ActivityManager activityManager;  // singleton, to be defined in main.cpp
