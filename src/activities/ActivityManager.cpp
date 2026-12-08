#include "ActivityManager.h"
#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"
#include <bobo/time.h>
#include <BoardConfig.h>
#include <ComicBook.h>
#include <I18n.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <HalDisplay.h>
#include <HalHaptics.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <bobo/power.h>
#include <Memory.h>
#include <TrustedTime.h>
#include <Utf8.h>
#include <cstdio>
#include "fontIds.h"
#include <VectorFontSupport.h>
#include <WeReadStore.h>
#include <algorithm>
#include <cstdlib>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "HapticFeedback.h"
#include "SilentRestart.h"
#include "ai/AiAssistantActivity.h"
#include "ai/CapsuleQueue.h"
#include "ai/CapsuleRecordActivity.h"
#include "ai/CapsuleRecorder.h"
#include "ai/VoiceAssistant.h"
#include "apps/AppsActivity.h"
#include "RecentBooksStore.h"
#include "apps/AppEngines.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "boot_sleep/BootActivity.h"
#include "boot_sleep/SleepActivity.h"
#include "components/HeaderBackTapTarget.h"
#include "components/MainTabBarHelper.h"
#include "components/SystemTextAa.h"
#include "components/UITheme.h"
#include "reading/LibraryEvents.h"
#include "home/CrashActivity.h"
#include "home/HomeActivity.h"
#include "home/MeActivity.h"
#include "home/TasksActivity.h"
#include "network/CrossPointWebServerActivity.h"
#include "network/UsbDriveActivity.h"
#include "ai/AiSettingsActivity.h"
#if __has_include("pet/PetHome.h")
#include "pet/PetHome.h"  // BOBO_PET_HOME: the pet page and its attributes (2.6: off)
#endif
// The AI key's tap on a tab screen opens the pet page (BOBO_PET_HOME) or, in 2.6,
// the conversation itself.
#if __has_include("pet/PetEntry.h") && defined(BOBO_PET_HOME) && BOBO_PET_HOME
#include "pet/PetEntry.h"
#define BOBO_HAS_PET_ENTRY 1
#else
#define BOBO_HAS_PET_ENTRY 0
#endif
#include "reader/ReaderActivity.h"
#include "reader/ReaderPerf.h"
#include "reading/ChoiceActivity.h"
#include "reading/LibraryEvents.h"
#include "settings/SettingsActivity.h"
#include "util/FrontlightPanelActivity.h"
#include "util/FullScreenMessageActivity.h"
#include "weread/WeReadAccountActivity.h"
#include "weread/WeReadBookActivity.h"
#include "weread/WeReadDiscoverActivity.h"
#include "weread/WeReadMeActivity.h"
#include "weread/WeReadSession.h"
#include "weread/WeReadShelfActivity.h"
#include "boboread/BoBoReadActivity.h"
#include <bobo/os.h>
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
static portMUX_TYPE activityManagerSpinlock = portMUX_INITIALIZER_UNLOCKED;

namespace {
// A local book opening holds the 微信读书 session back until its first page is up
// (or this deadline passes): entering it scans the reading records on the card.
uint32_t s_sessionDeferUntil = 0;
// Taps queued while a screen is busy: a repeat of the one before it.
constexpr uint32_t kRepeatTapMs = 1500;
constexpr int kRepeatTapPx = 40;

// BOOT is a separate, held Confirm on Metalio (S3 GPIO0 / Plus GPIO61).
// A logical OK can also be Home, Power or replay; other boards even synthesize
// raw Confirm from a shared pin. Leave all those to the page. The AI key is
// system-reserved, so a front-button remap no longer disables it
// (MappedInputManager::reservedAiKey keeps BOOT as Confirm).
bool physicalAiKeyDown(const MappedInputManager& input) {
  return (BoardConfig::isMetalioEInk4() || BoardConfig::isMetalioEInk4Plus()) && !input.replaying() &&
         input.isPressed(MappedInputManager::Button::Confirm) &&
         input.getPressedFrontButton() == bobo::input::BTN_CONFIRM;
}
}  // namespace

void ActivityManager::begin() {
#if defined(configNUM_CORES) && configNUM_CORES > 1
  constexpr bobo::os::Core renderTaskCore = bobo::os::Core::App;
#else
  constexpr bobo::os::Core renderTaskCore = bobo::os::Core::Background;
#endif
#if CROSSPOINT_VECTOR_FONTS
  // FreeType rasterization runs on this task, and the deepest observed chain
  // is a glyph fault DURING LAYOUT: expat + parser + line-layout frames
  // (~3.5KB on Xtensa) with the scan converter's FT_RENDER_POOL_SIZE (4KB)
  // stack-resident band pool on top — a measured ~8KB peak that trips the
  // canary on an 8KB stack. Vector-font boards all have PSRAM-class RAM.
  constexpr uint32_t renderTaskStackBytes = 16384;
#else
  constexpr uint32_t renderTaskStackBytes = 8192;
#endif
  bobo::os::spawn(
      {"ActivityManagerRender",
      renderTaskStackBytes,  // Stack size
      bobo::os::kPriorityUi,  // = loop()'s: input waits on the render lock, not on CPU
      renderTaskCore},  // Keep long renders/cover decodes off CPU 0's idle watchdog when available
      &renderTaskTrampoline,
      this,  // Parameters
      &renderTaskHandle  // Task handle
  );
  assert(renderTaskHandle != nullptr && "Failed to create render task");
}

void ActivityManager::renderTaskTrampoline(void* param) {
  auto* self = static_cast<ActivityManager*>(param);
  self->renderTaskLoop();
}

void ActivityManager::renderTaskLoop() {
  while (true) {
    // The panel's analog stays up between refreshes (vendor parity). No idle timer
    // drops it: a waveform started from analog off is under-driven. It goes down
    // only before deep sleep (goToSleep).
    // System-wide text AA (components/SystemTextAa.h): a screen shown black and white for a quick update owes its
    // grey; the wait ends for it once the screen has been still long enough.
    const uint32_t aaWaitMs = systemTextAa().catchUpWaitMs(bobo::os::now_ms());
    const bool woken = bobo::os::notify_take(true, aaWaitMs == SystemTextAa::kNoCatchUp ? bobo::os::kForever
                                                                                         : bobo::os::ms(aaWaitMs)) != 0;
    // Acquire the lock before reading currentActivity to avoid a TOCTOU race
    // where the main task deletes the activity between the null-check and render().
    RenderLock lock;
    if (!woken) {  // no render asked for: the owed grey, if the screen that owes it is still the one shown
      bobo::power::Constraint powerLock("render");
      systemTextAa().catchUp(renderer,
                             currentActivity && !sleeping_.load() && pendingMainTab_.load() == MainTab::None &&
                                 lastRenderedActivity == currentActivity.get(),
                             bobo::os::now_ms());
      continue;
    }
    if (currentActivity && !sleeping_.load() && pendingMainTab_.load() == MainTab::None) {
      bobo::power::Constraint powerLock("render");  // Ensure we don't go into low-power mode while rendering
      // Night mode is a global output polarity applied to every activity.
      // The sleep screen forces normal polarity itself (SleepActivity).
      display.setInverted(SETTINGS.screenInverted != 0);
      renderer.beginUiFrame(!currentActivity->isReaderActivity());
      // Not while a book is anywhere on the stack: the reader and its dialogs keep the reader's own paths.
      systemTextAa().beginFrame(renderer, !isReaderActivity() && !SystemTextAa::excludedScreen(currentActivity->name),
                                currentActivity.get() != lastRenderedActivity);
      currentActivity->render(std::move(lock));
      {
        RenderLock frameEnd;  // render() may have let the lock go
        systemTextAa().endFrame(renderer);
      }
      renderer.endUiFrame();
      lastRenderedActivity = currentActivity.get();
    }
    // Notify any task blocked in requestUpdateAndWait() that the render is done.
    bobo::os::TaskHandle waiter = nullptr;
    taskENTER_CRITICAL(&activityManagerSpinlock);
    waiter = waitingTaskHandle;
    waitingTaskHandle = nullptr;
    taskEXIT_CRITICAL(&activityManagerSpinlock);
    if (waiter) {
      bobo::os::notify_increment(waiter);
    }
  }
}

void ActivityManager::loop() {
  // The screen in front decides its back-swipe bands: the left one's width (light apps: 5 %), the right edge (lists).
  if (currentActivity) mappedInput.setBackEdges(currentActivity->backEdgeFraction(), currentActivity->rightEdgeBack());
  // API 8: only the screen in front may borrow keys; anything covering an app takes them back.
  {
    uint32_t owner = 0;
    uint16_t keys = 0;
    uint8_t gestures = 0;
    if (currentActivity && !sleeping_.load()) currentActivity->buttonClaim(owner, keys, gestures);
    mappedInput.setAppClaim(owner, keys, gestures);
  }
  // An armed key must see its own up frame. Otherwise a quick second down
  // can extend the first press to 500 ms. All other swallowed releases stay private.
  if (mappedInput.consumeSuppressedRelease() &&
      (voiceKey_ != VoiceKey::Armed || mappedInput.isPressed(MappedInputManager::Button::Confirm))) {
    return;
  }

  if (currentActivity && currentActivity->requiresExclusiveStorageLoop()) {
    currentActivity->loop();
    // An exclusive-storage activity must restart rather than navigate away:
    // processing a pending action here could re-enable filesystem users while
    // the USB host still owns the raw SD card.
    if (requestedUpdate.exchange(false) && renderTaskHandle) {
      bobo::os::notify_increment(renderTaskHandle);
    }
    return;
  }

  if (currentActivity) {
    if ((!currentActivity->ownsBackHold() && mappedInput.wasLongPressed(MappedInputManager::Button::Back, 700)) ||
        mappedInput.wasHeaderBackLongPress()) {
      inputHead_ = inputCount_ = 0;
      preemptVoiceKey(physicalAiKeyDown(mappedInput));
      LOG_INF("INPUT", "Long Back: home");
      goHome();
      return;
    }
    if (!currentActivity->isHomeActivity() && mappedInput.wasHomeGesture()) {
      preemptVoiceKey(physicalAiKeyDown(mappedInput));
      if (currentActivity->handleHomeGesture()) {
        return;
      }
      goHome();
      return;
    }

    // Tap-first control-center entry: a tap on the status-bar band of the
    // top-level tab screens opens it, mirroring the top-edge swipe (which some
    // panels' etched glass makes unreliable). The reader keeps its clean page
    // (no status bar there to tap). Touch boards only, like the swipe itself.
    // A screen that suppresses global input (capsule recording) keeps both off.
    const bool globalInput = !currentActivity->suppressesGlobalInput();
    bool statusBarTap = false;
    bool tabHandled = false;
    if (globalInput && mappedInput.hasTouch() && !isReaderActivity()) {
      int tx = 0;
      int ty = 0;
      // The header back button shares this band; its taps stay Back.
      if (mappedInput.wasScreenTapped(tx, ty)) {
        const auto currentTab = currentActivity->mainTab();
        const auto tab = MainTabBarHelper::tabAt(tx, ty, renderer, currentTab);
        const bool inTabBar = tx >= 0 && tx < renderer.getScreenWidth() &&
                              ty >= renderer.getScreenHeight() - MainTabBarHelper::TAB_BAR_HEIGHT &&
                              ty < renderer.getScreenHeight();
        if (currentTab != MainTab::None && (tab != MainTab::None || inTabBar)) {
          if (tab != MainTab::None) {
            // Reselects and an already queued target are not new accepted actions.
            if (tab != currentTab && tab != pendingMainTab_.load()) haptic_feedback::touchAction();
            pendingActivity.reset();
            pendingAction = PendingAction::None;
            pendingMainTab_.store(tab == currentTab ? MainTab::None : tab);
            mainTabQueuedAt_ = bobo::time::millis();
          }
          tabHandled = true;
        } else if (ty < 36 && !HeaderBackTapTarget::contains(tx, ty) && !HeaderActionTapTarget::contains(tx, ty)) {
          statusBarTap = true;
        } else {
          MappedInputManager::injectTap(tx, ty);
        }
      }
    }
    if (globalInput && currentActivity->name != "FrontlightPanel" &&
        (statusBarTap || mappedInput.wasTopEdgeDownSwipe())) {
      haptic_feedback::touchAction();
      preemptVoiceKey(physicalAiKeyDown(mappedInput));
      pushActivity(std::make_unique<FrontlightPanelActivity>(renderer, mappedInput));
      return;
    }
    if (globalInput && !tabHandled && !statusBarTap && openArcMenu()) return;  // the thumb-arc quick menu

    // Only the dedicated physical AI key participates; logical OK is page input.
    if (tabHandled) {
      preemptVoiceKey(physicalAiKeyDown(mappedInput));
    } else if (handleVoiceKey()) {
      return;
    }

    if (pendingMainTab_.load() != MainTab::None) {
      RenderLock lock(RenderLock::Mode::Try);
      if (lock.ownsLock()) {
        const auto target = pendingMainTab_.exchange(MainTab::None);
        lock.unlock();
        LOG_DBG("NAV", "Switch target=%u queued=%lums", unsigned(target), bobo::time::millis() - mainTabQueuedAt_);
        goToMainTab(target);
      }
      tabHandled = true;
    }

    // Note: do not hold a lock here, the loop() method must be responsible for acquire one if needed
    if (!tabHandled && pendingAction == PendingAction::None) {
      if (currentActivity->buffersInputDuringRender())
        dispatchBufferedInput();
      else
        currentActivity->loop();
    }
    if (voiceKeyInjected_) {
      // Drop any edge the page did not read, not unrelated input next frame.
      MappedInputManager::endReplay();
      voiceKeyInjected_ = false;
    }
  }

  if (pendingAction == PendingAction::None && pendingMainTab_.load() == MainTab::None) {
    if (bobo::svc::systemReader().queued()) launchGrantedReader(false);
    else bobo::svc::systemReader().dispatchResume();
  }

  while (pendingAction != PendingAction::None) {
    if (pendingAction == PendingAction::Pop) {
      RenderLock lock(RenderLock::Mode::Try);
      if (!lock.ownsLock()) break;

      if (!currentActivity) {
        // Should never happen in practice
        LOG_ERR("ACT", "Pop set but currentActivity is null; ignoring pop request");
        pendingAction = PendingAction::None;
        continue;
      }

      ActivityResult pendingResult = std::move(currentActivity->result);
      const ArcMenuExit arcExit = arcMenuExit();  // leaving the arc quick menu: its choice, its kept frame

      // Destroy the current activity
      exitActivity(lock);
      pendingAction = PendingAction::None;

      if (stackActivities.empty()) {
        LOG_DBG("ACT", "No more activities on stack, going home");
        lock.unlock();  // goHome may acquire its own lock
        goHome();
        continue;  // Will launch goHome immediately
      } else {
        currentActivity = std::move(stackActivities.back());
        stackActivities.pop_back();
        if (arcExit.keepFrame) lastRenderedActivity = currentActivity.get();
        LOG_DBG("ACT", "Popped from activity stack, new size = %zu", stackActivities.size());
        // Handle result if necessary
        if (currentActivity->resultHandler) {
          LOG_DBG("ACT", "Handling result for popped activity");
          // Move it here to avoid the case where handler calling another startActivityForResult()
          auto handler = std::move(currentActivity->resultHandler);
          currentActivity->resultHandler = nullptr;
          lock.unlock();  // Handler may acquire its own lock
          handler(pendingResult);
        }

        // Re-render the popped activity (not after the arc quick menu: it put back the pixels it covered)
        if (pendingAction == PendingAction::None && !arcExit.keepFrame) requestUpdate();
        if (arcExit.item >= 0 && pendingAction == PendingAction::None) runArcMenuItem(arcExit.item);

        // Handler may request another pending action, we will handle it in the next loop iteration
        continue;
      }

    } else if (pendingActivity) {
      // Keep pumping touch/haptics while the panel is finishing its waveform.
      RenderLock lock(RenderLock::Mode::Try);
      if (!lock.ownsLock()) break;
      const bool fromReader = isReaderActivity();

      if (pendingAction == PendingAction::Replace) {
        // Destroy the current activity
        exitActivity(lock);
        // Clear the stack
        while (!stackActivities.empty()) {
          stackActivities.back()->onExit();
          stackActivities.pop_back();
        }
      } else if (pendingAction == PendingAction::Push) {
        // Move current activity to stack
        stackActivities.push_back(std::move(currentActivity));
        // The parent's header back rect must not route taps on the pushed
        // screen (which may draw no header of its own).
        HeaderBackTapTarget::clear();
        HeaderActionTapTarget::clear();
        LOG_DBG("ACT", "Pushed to activity stack, new size = %zu", stackActivities.size());
      }
      pendingAction = PendingAction::None;
      inputHead_ = inputCount_ = 0;
      MappedInputManager::endReplay();
      currentActivity = std::move(pendingActivity);
      enteredFromReader_ = fromReader;

      lock.unlock();  // onEnter may acquire its own lock
      currentActivity->onEnter();
      if (!currentActivity->isWeReadApp() && currentActivity->mainTab() != MainTab::None)
        weReadOrigin_ = currentActivity->mainTab();
      if (followUpActivity_ && pendingAction == PendingAction::None) pushActivity(std::move(followUpActivity_));

      // onEnter may request another pending action, we will handle it in the next loop iteration
      continue;
    }
  }

  syncWeReadSession();

  if (requestedUpdate.exchange(false)) {
    // Using direct notification to signal the render task to update
    // Increment counter so multiple rapid calls won't be lost
    if (renderTaskHandle) {
      bobo::os::notify_increment(renderTaskHandle);
    }
  }
}

// A higher-priority action owns this frame, even if it handles Home in place
// or reselects the current tab without leaving a pending navigation object.
void ActivityManager::preemptVoiceKey(bool downEdge) {
  if (voiceKey_ == VoiceKey::Armed) {
    voiceKey_ = VoiceKey::Idle;
    if (voiceKeyPrewarmed_) voice::capsule::cancelPrewarm();
    voiceKeyPrewarmed_ = false;
  }
  if (downEdge) mappedInput.swallowRelease(MappedInputManager::Button::Confirm);
}

bool ActivityManager::handleVoiceKey() {
  using Button = MappedInputManager::Button;
  namespace capsule = voice::capsule;
  capsule::service();
  // A push can wait on render or be superseded by another navigation. Do
  // not leave a warmed module behind when its intended page never enters.
  if (voiceKeyHandoff_ && (!pendingActivity || (pendingActivity->name != "AiAssistant" &&
                                                pendingActivity->name != "CapsuleRecord"))) {
    voiceKeyHandoff_ = false;
    if (currentActivity->name != "CapsuleRecord" && !voice::assistant().running()) capsule::cancelPrewarm();
  }
  const bool down = physicalAiKeyDown(mappedInput);
  if (voiceKey_ == VoiceKey::Idle && !down) return false;
  const bool navigating = pendingAction != PendingAction::None || pendingMainTab_.load() != MainTab::None;
  const bool available = mappedInput.hasTouch() && !currentActivity->suppressesGlobalInput() &&
                         !isReaderActivity() && !currentActivity->isWeReadApp() && !WeReadSession::active();
  if (voiceKey_ == VoiceKey::Armed && (navigating || !available || down)) {
    // Never join two presses into one hold, or deliver an orphan OK on the new page.
    preemptVoiceKey(down);
    return !navigating;
  }
  const bool route = SETTINGS.aiVoiceRoute != 0;
  const bool sheet = currentActivity->name == "AiAssistant";
  // Only the existing sheet may reclaim its own pending close, not a push,
  // replacement or tab change. Let every other queued navigation commit.
  const bool reopen = down && available && sheet && route && pendingAction == PendingAction::Pop && !pendingActivity &&
                      pendingMainTab_.load() == MainTab::None;
  if (navigating && !reopen) {
    if (down) mappedInput.swallowRelease(Button::Confirm);
    return false;
  }
  if (!available) return false;
  if (voiceKey_ == VoiceKey::Holding) voiceKey_ = VoiceKey::Idle;  // back from the capsule page
  if (voiceKey_ == VoiceKey::Armed) {
    if (!mappedInput.isPressed(Button::Confirm)) {
      voiceKeyShortPress();
      return !voiceKeyInjected_;
    }
    const uint32_t heldMs = bobo::time::millis() - voiceKeyAt_;
    // A press still down after kPrewarmMs is likely a hold: wake the audio module.
    if (!voiceKeyPrewarmed_ && heldMs >= capsule::kPrewarmMs) {
      voiceKeyPrewarmed_ = true;
      capsule::prewarm();
    }
    if (heldMs < capsule::kHoldMs) return true;
    voiceKey_ = VoiceKey::Holding;
    const bool prewarmed = voiceKeyPrewarmed_;
    voiceKeyPrewarmed_ = false;  // the recording takes the module over
    // A blocked recording still opens the page: it explains why. The hold is
    // confirmed by a buzz once the microphone is live (CapsuleRecordActivity).
    if (capsule::canStart()) capsule::cancelUpload();
    const int64_t now = trustedtime::trustedNow();
    // On a capsule's page (its 胶囊仓 view, BoBo's conversation) the recording adds to that capsule.
    auto page = makeUniqueNoThrow<CapsuleRecordActivity>(renderer, mappedInput, now > 0 ? now * 1000 : 0, false,
                                                         currentActivity->capsuleRef(),
                                                         currentActivity->capsuleTitle());
    if (page) {
      pushActivity(std::move(page));
      voiceKeyHandoff_ = prewarmed;
    } else {
      LOG_ERR("ACT", "OOM: capsule page");
      voiceKey_ = VoiceKey::Idle;
      if (prewarmed) capsule::cancelPrewarm();
    }
    return true;
  }

  if (!down) return false;
  if (currentActivity->name == "ButtonRemap") return false;  // capturing a raw key for remapping
  // A page with a Confirm hold of its own (keyboard, Wi-Fi) keeps the key.
  if (currentActivity->ownsConfirmHold()) return false;
  // Returning to Pet from a closing voice sheet may overlap audio teardown.
  // A key on Pet is never its explicit Talk action, even in that window.
  const bool onPet = BOBO_HAS_PET_ENTRY && currentActivity->name == "Pet";
  const bool chat = sheet || (!onPet && voice::assistant().running());
  if (chat) {
    // No chosen service: the open sheet handles Confirm itself. A live
    // conversation keeps its instant interrupt/retry/close (never open Pet).
    if (!route) return false;
    mappedInput.swallowRelease(Button::Confirm);
    if (sheet) {
      if (reopen) pendingAction = PendingAction::None;
      static_cast<AiAssistantActivity*>(currentActivity.get())->onVoiceKey();
    } else {
      pushActivity(std::make_unique<AiAssistantActivity>(renderer, mappedInput));
    }
    return true;
  }
  // Default to the page's OK on lists/dialogs. The tab screens take the tap as the
  // AI key's (the pet page with BOBO_PET_HOME, else the conversation); Onboarding
  // opts in only on its two key-demo steps (suppressesGlobalInput above). Pet owns
  // no second-click shortcut.
  voiceKeyPetTap_ = currentActivity->mainTab() != MainTab::None || onPet || currentActivity->name == "Onboarding";
  if (!capsule::supported()) {
    if (!voiceKeyPetTap_) return false;
    mappedInput.swallowRelease(Button::Confirm);
    voiceKeyShortPress();  // no capsule hold to distinguish on a key-only build
    return true;
  }
  if (!voiceKeyPetTap_ && !route && !capsule::canStart()) return false;
  mappedInput.swallowRelease(Button::Confirm);
  voiceKey_ = VoiceKey::Armed;
  voiceKeyAt_ = bobo::time::millis();
  voiceKeyPrewarmed_ = false;
  return true;
}

void ActivityManager::voiceKeyShortPress() {
  using Button = MappedInputManager::Button;
  voiceKey_ = VoiceKey::Idle;
  const bool prewarmed = voiceKeyPrewarmed_;
  voiceKeyPrewarmed_ = false;
  if (voiceKeyPetTap_) {
#if BOBO_HAS_PET_ENTRY
    if (prewarmed) voice::capsule::cancelPrewarm();  // a local page needs no audio
    if (currentActivity->name != "Pet" && !pet::openPage(renderer, mappedInput)) LOG_ERR("ACT", "OOM: pet page");
#else
    // 2.6: the AI key is for talking - what the pet page's
    // 对话 opened: the current service's conversation (Entry::Key: the first BoBo chat
    // asks once about the reading habits), or the AI settings when none is chosen.
    if (SETTINGS.aiVoiceRoute != 0) {
      // The chat reuses the audio module the press woke.
      auto sheet = makeUniqueNoThrow<AiAssistantActivity>(renderer, mappedInput, AiAssistantActivity::Entry::Key);
      if (sheet) {
        pushActivity(std::move(sheet));
        voiceKeyHandoff_ = prewarmed;
      } else {
        LOG_ERR("ACT", "OOM: chat");
        if (prewarmed) voice::capsule::cancelPrewarm();
      }
      return;
    }
    if (prewarmed) voice::capsule::cancelPrewarm();  // a local page needs no audio
    auto settings = makeUniqueNoThrow<AiSettingsActivity>(renderer, mappedInput);
    if (settings)
      pushActivity(std::move(settings));
    else
      LOG_ERR("ACT", "OOM: AI settings");
#endif
    return;
  }
  if (prewarmed) voice::capsule::cancelPrewarm();
  // The page gets the Confirm the tap stood for; the key already buzzed.
  MappedInputManager::injectButtonPress(Button::Confirm, false);
  MappedInputManager::injectButtonRelease(Button::Confirm);
  voiceKeyInjected_ = true;
}

void ActivityManager::openPetFromPowerKey() {
  if (!currentActivity) return;
  if (currentActivity->name == "ButtonRemap" || currentActivity->name == "Sleep" ||
      currentActivity->name == "PowerOff" || currentActivity->name == "Boot" || currentActivity->name == "Crash") {
    return;
  }
#if BOBO_HAS_PET_ENTRY
  if (currentActivity->name != "Pet" && !pet::openPage(renderer, mappedInput)) {
    LOG_ERR("ACT", "OOM: pet page");
  }
#else
#if defined(BOBO_LITE) && BOBO_LITE
  // BoBoLite (E39P1, no PSRAM): a voice chat does not fit (VoiceAssistant::start refuses it), so the click records
  // a 闪念胶囊 instead - the arc menu's capsule entry, started by a tap and running until a key press. A second
  // click while that page is up is that key press: it stops and saves.
  if (currentActivity->name == "CapsuleRecord") {
    MappedInputManager::injectButtonPress(MappedInputManager::Button::Confirm, false);
    MappedInputManager::injectButtonRelease(MappedInputManager::Button::Confirm);
    return;
  }
  {
    // The same page as runArcMenuItem's capsule entry (arcmenu is declared further down this file).
    namespace capsule = voice::capsule;
    if (capsule::canStart()) capsule::cancelUpload();
    const int64_t now = trustedtime::trustedNow();
    std::unique_ptr<Activity> page(
        new (std::nothrow) CapsuleRecordActivity(renderer, mappedInput, now > 0 ? now * 1000 : 0, true));
    if (page)
      pushActivity(std::move(page));
    else
      LOG_ERR("ACT", "OOM: capsule page");
  }
  return;
#endif
  if (currentActivity->name == "AiAssistant") {
    static_cast<AiAssistantActivity*>(currentActivity.get())->onVoiceKey();
    return;
  }
  if (SETTINGS.aiVoiceRoute != 0) {
    auto sheet = makeUniqueNoThrow<AiAssistantActivity>(renderer, mappedInput, AiAssistantActivity::Entry::Key);
    if (sheet)
      pushActivity(std::move(sheet));
    else
      LOG_ERR("ACT", "OOM: chat");
    return;
  }
  if (currentActivity->name != "AiSettings") {
    auto settings = makeUniqueNoThrow<AiSettingsActivity>(renderer, mappedInput);
    if (settings)
      pushActivity(std::move(settings));
    else
      LOG_ERR("ACT", "OOM: AI settings");
  }
#endif
}

void ActivityManager::captureDeferredInput() {
  auto append = [this](DeferredInput event) {
    event.queuedAt = bobo::time::millis();
    // A second tap on the same spot while the screen is busy repeats the first
    // (it seemed not to take): replaying it would run the action twice.
    if (event.kind == DeferredInput::Kind::Tap && inputCount_ > 0) {
      const auto& last = inputQueue_[(inputHead_ + inputCount_ - 1) % inputQueue_.size()];
      if (last.kind == DeferredInput::Kind::Tap && event.queuedAt - last.queuedAt < kRepeatTapMs &&
          std::abs(event.x - last.x) < kRepeatTapPx && std::abs(event.y - last.y) < kRepeatTapPx) {
        LOG_DBG("INPUT", "Dropped a repeated tap");
        return;
      }
    }
    if (inputCount_ == inputQueue_.size()) {
      LOG_DBG("INPUT", "Deferred input queue full");
      return;
    }
    inputQueue_[(inputHead_ + inputCount_) % inputQueue_.size()] = event;
    ++inputCount_;
  };
  int x = 0, y = 0;
  int sx = 0, sy = 0, ex = 0, ey = 0;
  bool swiped = false;
  // Consuming a long-press suppresses the rest of the contact (its hold and
  // its release edge), so screens with press-and-drag controls opt out.
  if (currentActivity->capturesScreenLongPress() && mappedInput.wasScreenLongPress(x, y)) {
    append(
        {DeferredInput::Kind::LongTap, static_cast<int16_t>(x), static_cast<int16_t>(y), 0, mappedInput.getHeldTime()});
  } else if (mappedInput.wasScreenTapped(x, y)) {
    if (HeaderBackTapTarget::contains(x, y))
      append({DeferredInput::Kind::Release, 0, 0, static_cast<uint8_t>(MappedInputManager::Button::Back), 0});
    else
      append(
          {DeferredInput::Kind::Tap, static_cast<int16_t>(x), static_cast<int16_t>(y), 0, mappedInput.getHeldTime()});
  } else if (mappedInput.wasSwipe(sx, sy, ex, ey) != MappedInputManager::SwipeDir::None) {
    // Replayed whole (Today's carousel, page turns): the replay is also the
    // contact's release edge and, from the left edge, its Back.
    DeferredInput swipe{DeferredInput::Kind::Swipe, static_cast<int16_t>(sx), static_cast<int16_t>(sy), 0, 0};
    swipe.ex = static_cast<int16_t>(ex);
    swipe.ey = static_cast<int16_t>(ey);
    append(swipe);
    swiped = true;
  } else if (mappedInput.wasScreenTouchReleased()) {
    // A contact that ended as a drag or swipe is no tap, but FreeInkUI routing
    // still needs its release edge: without it the routing latch keeps the
    // contact "held" and the next touch anywhere drives the last slider.
    // Usually that edge lands while a render holds the lock (a drag repaints
    // every frame), so it has to queue like a tap does.
    append({DeferredInput::Kind::TouchEnd, -1, -1, 0, 0});
  }
  for (uint8_t i = 0; i <= static_cast<uint8_t>(MappedInputManager::Button::Down); ++i) {
    const auto button = static_cast<MappedInputManager::Button>(i);
    if (swiped && button == MappedInputManager::Button::Back && mappedInput.wasBackGesture()) continue;
    if (mappedInput.wasPressed(button, false)) append({DeferredInput::Kind::Press, 0, 0, i, mappedInput.getHeldTime()});
    if (mappedInput.wasReleased(button, false))
      append({DeferredInput::Kind::Release, 0, 0, i, mappedInput.getHeldTime()});
  }
}

void ActivityManager::dispatchBufferedInput() {
  // Fresh input can confirm accepted actions; only deferred input is replay-muted.
  if (inputCount_ == 0) {
    RenderLock liveLock(RenderLock::Mode::Try);
    if (liveLock.ownsLock()) {
      currentActivity->loop();
      return;
    }
  }
  captureDeferredInput();
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  // One main-loop batch -> one render notification. Keyboard bursts retain
  // every key, without spending a full panel refresh on every queued event.
  if (inputCount_ == 0) {
    currentActivity->loop();
    return;
  }
  while (inputCount_ > 0 && pendingAction == PendingAction::None) {
    const auto event = inputQueue_[inputHead_];
    inputHead_ = (inputHead_ + 1) % inputQueue_.size();
    --inputCount_;
    LOG_DBG("INPUT", "dispatch %s after %lu ms", currentActivity->name.c_str(), bobo::time::millis() - event.queuedAt);
    MappedInputManager::beginReplay(event.heldMs, event.kind == DeferredInput::Kind::LongTap);
    if (event.kind == DeferredInput::Kind::Tap || event.kind == DeferredInput::Kind::LongTap)
      MappedInputManager::injectTap(event.x, event.y);
    else if (event.kind == DeferredInput::Kind::Swipe) {
      MappedInputManager::injectSwipe(event.x, event.y, event.ex, event.ey);
      MappedInputManager::injectTouchEnd();
    } else if (event.kind == DeferredInput::Kind::TouchEnd)
      MappedInputManager::injectTouchEnd();
    else if (event.kind == DeferredInput::Kind::Press)
      MappedInputManager::injectButtonPress(static_cast<MappedInputManager::Button>(event.button));
    else
      MappedInputManager::injectButtonRelease(static_cast<MappedInputManager::Button>(event.button));
    currentActivity->loop();
    MappedInputManager::endReplay();
    if (!currentActivity->canBatchBufferedInput()) break;
  }
}

void ActivityManager::exitActivity(const RenderLock& lock) {
  // Note: lock must be held by the caller
  inputHead_ = inputCount_ = 0;
  MappedInputManager::endReplay();
  if (currentActivity) {
    if (lastRenderedActivity == currentActivity.get()) lastRenderedActivity = nullptr;
    currentActivity->onExit();
    currentActivity.reset();
  }
  // The outgoing screen's header back button must not eat taps on the next
  // screen; the next header draw re-records it.
  HeaderBackTapTarget::clear();
  HeaderActionTapTarget::clear();
}

void ActivityManager::replaceActivity(std::unique_ptr<Activity>&& newActivity) {
  mappedInput.resetHomeButtonInput();
  followUpActivity_.reset();
  // Note: no lock here, this is usually called by loop() and we may run into deadlock
  if (currentActivity) {
    // Defer launch if we're currently in an activity, to avoid deleting the current activity
    // leading to the "delete this" problem
    pendingActivity = std::move(newActivity);
    pendingAction = PendingAction::Replace;
  } else {
    // No current activity, safe to launch immediately
    currentActivity = std::move(newActivity);
    currentActivity->onEnter();
  }
}

void ActivityManager::goToFileTransfer() {
  replaceActivity(std::make_unique<CrossPointWebServerActivity>(renderer, mappedInput));
}

void ActivityManager::goToJoinNetwork() {
  // Post heap-defrag reboot: enter the web-server activity straight in Join
  // Network mode (skips mode selection, does not reboot again).
  replaceActivity(std::make_unique<CrossPointWebServerActivity>(renderer, mappedInput, /*startInJoinNetwork=*/true));
}

void ActivityManager::goToUsbDrive() {
#if FREEINK_CAP_USB_MSC
  auto activity = makeUniqueNoThrow<UsbDriveActivity>(renderer, mappedInput);
  if (!activity) {
    LOG_ERR("ACT", "OOM: USB Drive activity");
    return;
  }
  replaceActivity(std::move(activity));
#else
  LOG_ERR("ACT", "USB Drive requested in a build without USB Drive capability");
#endif
}

void ActivityManager::goToSettings(const int page) {
  const auto target = page > static_cast<int>(SettingPage::Root) && page < static_cast<int>(SettingPage::Count)
                          ? static_cast<SettingPage>(page)
                          : SettingPage::Root;
  auto settings = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, target);
  if (settings) replaceActivity(std::move(settings));
}

void ActivityManager::showBookOpening(const char* title) {
  RenderLock lock;  // recursive: some input handlers already own this lock
  if (!renderer.hasFrameBuffer() || sleeping()) return;
  // drawPopup pushes the frame now; a queued render would wait for SD/font work to finish.
  // 正在打开《书名》…: only the title is shortened, so the closing 》 always shows.
  // Measured in the widest popup face a theme uses (Base: UI_12, bold).
  char message[192];
  const char* text = tr(STR_OPENING_BOOK);
  if (title && *title) {
    char name[128];  // bounds the glyph-width fitter for a very long filename; no SD metadata lookup
    utf8CopyTruncated(name, sizeof(name), title);
    for (char* c = name; *c; ++c)
      if (static_cast<unsigned char>(*c) < ' ') *c = ' ';
    const auto& m = UITheme::getInstance().getMetrics();
    const auto style = m.popupTextBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int width = renderer.getScreenWidth() - 2 * (m.contentSidePadding + m.popupMarginX + m.popupFrameThickness);
    snprintf(message, sizeof(message), tr(STR_OPENING_BOOK_FMT), "");
    const int room = width - renderer.getTextWidth(UI_12_FONT_ID, message, style);
    const auto fitted = room > 0 ? renderer.truncatedText(UI_12_FONT_ID, name, room, style) : std::string();
    if (!fitted.empty()) {
      snprintf(message, sizeof(message), tr(STR_OPENING_BOOK_FMT), fitted.c_str());
      text = message;
    }
  }
  GUI.drawPopup(renderer, text);
  lastRenderedActivity = nullptr;  // a failed open must repaint even a screen that normally retains its frame
}

void ActivityManager::goToReader(std::string path, const bool allowFastInitialRefresh, const ReaderEntry entry,
                                 const char* title, const std::string& engine) {
  if (path.empty() || !reading::bookPathAvailable(path)) {
    goHome();
    return;
  }
  namespace engines = apps::engines;
  const auto format = engines::formatOf(path);
  const bool extra = engines::engineOnly(format);
  // 微信读书's private copies never route to an engine and open privately only while it is installed.
  const bool weReadPath = reading::isWeReadBookPath(path);
  const bool interactive = currentActivity && currentActivity->name != "Boot" && !sleeping_.load();
  if (!weReadPath && (extra || engines::systemFormat(format))) {
    const auto saved = interactive ? engines::choiceFor(format) : std::string();
    // Native, with no preference: don't inspect apps or open the book just to route it.
    if (interactive && (extra || (!engine.empty() && engine != engines::kSystem) || !saved.empty()) &&
        engines::engineBookFile(path)) {
      auto candidates = engines::installed();
      auto decision = engines::pick(format, engine, saved, candidates);
      if (engine == engines::kOpenWith || decision.route == engines::Route::Choose) {
        std::vector<std::string> labels, ids;
        if (!extra) {
          labels.emplace_back(tr(STR_ENGINE_SYSTEM));
          ids.emplace_back(engines::kSystem);
        }
        for (const auto& c : candidates) {
          if (!c.usable || !c.handles(format)) continue;
          labels.push_back(c.label);
          ids.push_back(c.appId);
        }
        if (ids.empty()) return;
        auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_ENGINE_OPEN_WITH), "",
                                                      std::move(labels), 0);
        if (menu) currentActivity->startActivityForResult(std::move(menu),
            [this, path, allowFastInitialRefresh, entry, ids = std::move(ids)](const ActivityResult& result) {
              if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
              const int i = std::get<MenuResult>(result.data).action;
              if (i >= 0 && i < static_cast<int>(ids.size()))
                goToReader(path, allowFastInitialRefresh, entry, nullptr, ids[i]);
            });
        return;
      }
      if (decision.route == engines::Route::App) {
        if (const auto* app = apps::registry().find(decision.appId)) {
          apps::LaunchContext launch;
          launch.bookPath = path;
          const auto* known = RECENT_BOOKS.find(path);
          if (known && known->app == app->id) launch.ref = known->ref;
          if (auto screen = apps::makeAppActivity(*app, renderer, mappedInput, std::move(launch))) {
            if (extra || entry == ReaderEntry::LocalLibrary) reading::noteLocalBookOpened(path);
            pushActivity(std::move(screen));
            return;
          }
        }
      }
    }
    // Includes stale recents, failed app launches, boot and sleep. An image
    // folder whose *name* ends in e.g. .pdf is still a system comic.
    if (extra && !comic::isImageFolder(path)) {
      LOG_INF("ACT", "No available reader for %s", path.c_str());
      if (!interactive && !sleeping_.load()) goHome();
      return;
    }
  }
  readerperf::noteOpenRequested();
  if (entry != ReaderEntry::KeepFrame) {
    std::string name;
    if (!title || !*title) {
      // The file name without its extension. Never a parent directory or a WeRead cache marker.
      const auto slash = path.find_last_of('/');
      name = path.substr(slash == std::string::npos ? 0 : slash + 1);
      const auto dot = name.find_last_of('.');
      if (dot != std::string::npos && dot > 0) name.resize(dot);
      if (name == "reader" || (!name.empty() && name[0] == '.')) name.clear();
      title = name.c_str();
    }
    showBookOpening(title);
  }
  if (entry == ReaderEntry::LocalLibrary) reading::noteLocalBookOpened(path);
  // A book opens the 微信读书 app; on a fragmented heap it opens after a
  // silent restart instead.
  if (!WeReadSession::active() && WeReadSession::needsFreshHeap()) {
    APP_STATE.openEpubPath = path;
    APP_STATE.saveToFile();
    silentRestartToReader();
  }

  // Looked up only after the wait message is on the panel.
  char nativeId[64] = {};
  const bool privateBook =
      weReadPath && weread::installed() && WeReadStore::findBookIdForPath(path, nativeId, sizeof(nativeId));
  if (privateBook) {
    const auto privatePath = WeReadStore::bookDirectory(nativeId) + "/reader.bobo";
    if (bobo::storage::exists(privatePath.c_str())) path = privatePath;
  }
  s_sessionDeferUntil = nativeId[0] ? 0 : bobo::time::millis() + 5000;
  auto activity = ReaderActivity::create(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  if (activity) {
    rememberReaderReturn();
    // A local book with no screen to return to (opened after a silent restart) goes back to BoBo阅读.
    if (!nativeId[0] && readerReturnTab_ == MainTab::None && !readerReturnTop_) readerReturnBoBo_ = true;
    replaceActivity(std::move(activity));
  } else {
    requestUpdate();  // restore the source screen on allocation failure
  }
}

// The grant routes directly to the reader factory, never through the library/WeRead path rewrite.
bool ActivityManager::launchGrantedReader(bool afterReset) {
  using namespace bobo::svc;
  auto& nav = systemReader();
  ReaderKey key;
  ReaderBook book;
  if (nav.claim(key, book) != Result::Ok) return false;
  readerperf::noteOpenRequested();
  if (!afterReset) showBookOpening();
  if (!afterReset && !WeReadSession::active() && WeReadSession::needsFreshHeap()) {
    if (restartGrantedReader_ && nav.park(ReaderWake::SilentReader) == Result::Ok) {
      restartGrantedReader_();  // Dedicated RTC target. A missing ticket must never open a legacy book.
      nav.discard(key.caller);  // If the reset was suppressed, invalidate even a copy of the SD ticket.
      goHome();
      return false;
    }
    nav.finish(key, ReaderOutcome::Failed, -1, true);
    requestUpdate();
    return false;
  }
  auto reader = ReaderActivity::create(renderer, mappedInput, std::move(book.path), false);
  if (!reader) {
    nav.finish(key, ReaderOutcome::Failed, -1, true);
    requestUpdate();
    return false;
  }
  reader->bindGrant(key, book.source, nav.checkpointPercent());
  replaceActivity(std::move(reader));
  return true;
}

bobo::svc::Result ActivityManager::restoreReader(bobo::svc::ReaderWake wake) {
  using namespace bobo::svc;
  auto& nav = systemReader();
  const Result rc = nav.restore(wake);
  if (rc == Result::Ok) {
    // A terminal ticket or a failed open lands on Home, even if BootActivity was already installed.
    if (!nav.queued() || !launchGrantedReader(true)) goHome();
  }
  return rc;
}

bool ActivityManager::hasReaderContinuation() const { return bobo::svc::systemReader().active(); }
void ActivityManager::abandonReaderContinuation() {
  auto& nav = bobo::svc::systemReader();
  if (nav.active()) closeReaderGrant(nav.suspendedCaller(), false);
}

void ActivityManager::revokeReader(bobo::svc::ReaderCaller caller) { closeReaderGrant(caller, true); }

void ActivityManager::closeReaderGrant(bobo::svc::ReaderCaller caller, bool returnHome) {
  // Host safe point, not an Activity callback. Quiesce workers/render and destroy pinned readers BEFORE
  // releasing the grant. isReaderActivity() alone also matches unrelated reader-styled dialogs.
  const auto matches = [caller](const auto& a) {
    return a && a->grantedReader() && a->grantedReader()->belongsTo(caller);
  };
  bool close = false;
  {
    RenderLock lock;
    close = matches(pendingActivity) || matches(currentActivity) ||
            std::any_of(stackActivities.begin(), stackActivities.end(), matches);
    if (close) {
      pendingActivity.reset();
      followUpActivity_.reset();
      pendingAction = PendingAction::None;
      pendingMainTab_.store(MainTab::None);
      exitActivity(lock);
      while (!stackActivities.empty()) {
        stackActivities.back()->onExit();
        stackActivities.pop_back();
      }
    }
  }
  bobo::svc::systemReader().discard(caller);
  if (close && returnHome) goHome();
}

void ActivityManager::rememberReaderReturn() {
  if (isReaderActivity()) return;  // a book opened from a book returns where the first did
  readerReturnTab_ = MainTab::None;
  readerReturnWeRead_ = WeReadTab::Shelf;
  readerReturnBoBo_ = false;
  readerReturnTop_ = nullptr;
  // From the top down: a book page is reopened, the first tab below is its base.
  auto visit = [this](const Activity& activity) {
    if (!readerReturnTop_ && activity.name == "WeReadBook" &&
        !static_cast<const WeReadBookActivity&>(activity).readsOnEnter()) {
      const WeReadStore::ShelfRecord book = static_cast<const WeReadBookActivity&>(activity).record();
      readerReturnTop_ = [this, book] { return makeUniqueNoThrow<WeReadBookActivity>(renderer, mappedInput, book); };
    }
    if (activity.name == "BoBoRead") {
      readerReturnBoBo_ = true;
      return true;
    }
    if (activity.wereadTab() != WeReadTab::None) {
      readerReturnWeRead_ = activity.wereadTab();
      return true;
    }
    if (activity.mainTab() != MainTab::None) {
      readerReturnTab_ = activity.mainTab();
      return true;
    }
    return false;
  };
  if (currentActivity && visit(*currentActivity)) return;
  for (auto it = stackActivities.rbegin(); it != stackActivities.rend(); ++it)
    if (visit(**it)) return;
}

void ActivityManager::leaveReader() {
  if (readerReturnBoBo_) {
    readerReturnTop_ = nullptr;
    goToBoBoRead();
    return;
  }
  auto top = readerReturnTop_ && weread::installed() ? readerReturnTop_() : nullptr;
  readerReturnTop_ = nullptr;
  if (readerReturnTab_ != MainTab::None)
    goToMainTab(readerReturnTab_);
  else
    goToWeRead(readerReturnWeRead_);
  followUpActivity_ = std::move(top);
}

void ActivityManager::leaveWeRead() { goToMainTab(weReadOrigin_); }

void ActivityManager::goToBoBoRead() {
  auto activity = makeUniqueNoThrow<BoBoReadActivity>(renderer, mappedInput);
  if (activity) replaceActivity(std::move(activity));
}

void ActivityManager::goToSleep(bool fromTimeout, bool powerOffWallpaper) {
  // The lock screen is drawn here, on the caller's task, and the caller puts the
  // panel to sleep right after. Wait out any frame the render task is still on and
  // keep it out from now on: with loop()'s Try lock the sleep screen could be
  // skipped, and display.deepSleep() would overlap that frame's refresh.
  RenderLock lock;
  sleeping_.store(true);
  display.waitRefreshComplete();
  mappedInput.resetHomeButtonInput();
  followUpActivity_.reset();
  pendingActivity.reset();
  pendingAction = PendingAction::None;
  pendingMainTab_.store(MainTab::None);
  exitActivity(lock);
  while (!stackActivities.empty()) {
    stackActivities.back()->onExit();
    stackActivities.pop_back();
  }
  if (powerOffWallpaper) {
    // True off: no reader wake ticket, no poster or Quick Resume override.
    SleepActivity::drawBoBoWallpaper(renderer, false);
    display.waitRefreshComplete();
    return;
  }
  // onExit has sampled any covered reader under the render lock. No cancellation on sleep.
  const auto checkpoint = bobo::svc::systemReader().park(bobo::svc::ReaderWake::DeepSleep);
  if (checkpoint != bobo::svc::Result::Ok && checkpoint != bobo::svc::Result::NotFound)
    LOG_ERR("READER", "Reader continuation unavailable at sleep");
  currentActivity = std::make_unique<SleepActivity>(renderer, mappedInput, fromTimeout);
  currentActivity->onEnter();
  // HV off right after the lock frame (sleep settle is 0 since the upstream port);
  // deepSleep() follows once the caller is done.
  if (HalDisplay::sleepSettleMs() == 0) display.parkIfIdle();
}

void ActivityManager::goToBoot() { replaceActivity(std::make_unique<BootActivity>(renderer, mappedInput)); }

void ActivityManager::goToFullScreenMessage(std::string message, EpdFontFamily::Style style) {
  replaceActivity(std::make_unique<FullScreenMessageActivity>(renderer, mappedInput, std::move(message), style));
}

void ActivityManager::goHome(bool cleanInitialRefresh) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // From upstream crosspoint feat-metalio-eink4plus (#4279, MIT): leaving a book,
  // its anti-aliased greys and the page turns before them leave traces, so Home
  // is drawn clean (every pixel), as the vendor firmware does on a screen change
  // from greys. Screens opened from the book sit on the stack above the reader.
  if (BoardConfig::isMetalioEInk4Plus()) {
    bool fromBook = currentActivity && currentActivity->isReaderActivity();
    for (const auto& a : stackActivities) fromBook = fromBook || (a && a->isReaderActivity());
    if (fromBook) cleanInitialRefresh = true;
  }
#endif
  replaceActivity(std::make_unique<HomeActivity>(renderer, mappedInput, cleanInitialRefresh));
}
void ActivityManager::goToCrashReport() { replaceActivity(std::make_unique<CrashActivity>(renderer, mappedInput)); }

void ActivityManager::goToShelf() { goToWeRead(WeReadTab::Shelf); }

void ActivityManager::goToApps() {
  auto activity = makeUniqueNoThrow<AppsActivity>(renderer, mappedInput);
  if (activity) replaceActivity(std::move(activity));
}

void ActivityManager::goToMe() {
  auto activity = makeUniqueNoThrow<MeActivity>(renderer, mappedInput);
  if (activity) replaceActivity(std::move(activity));
}

void ActivityManager::goToTasks() {
  auto activity = makeUniqueNoThrow<TasksActivity>(renderer, mappedInput);
  if (activity) replaceActivity(std::move(activity));
}

void ActivityManager::goToWeReadAccount() {
  if (!weread::installed()) return;
  auto activity = makeUniqueNoThrow<WeReadAccountActivity>(renderer, mappedInput);
  if (activity) pushActivity(std::move(activity));
}

void ActivityManager::goToMainTab(MainTab tab) {
  switch (tab) {
    case MainTab::Recent:
      goHome();
      break;
    case MainTab::Shelf:
      goToShelf();
      break;
    case MainTab::Apps:
      goToApps();
      break;
    case MainTab::Tasks:
      goToTasks();
      break;
    case MainTab::Me:
      goToMe();
      break;
    default:
      break;
  }
}

void ActivityManager::goToWeRead(const WeReadTab tab) {
#if defined(BOBO_LITE) && BOBO_LITE
  // BoBoLite has no 微信读书: every way to its shelf lands on BoBo阅读 (the local books).
  (void)tab;
  goToBoBoRead();
  return;
#endif
  if (!weread::installed()) {
    goToBoBoRead();
    return;
  }
  std::unique_ptr<Activity> activity;
  switch (tab) {
    case WeReadTab::Discover:
      activity = makeUniqueNoThrow<WeReadDiscoverActivity>(renderer, mappedInput);
      break;
    case WeReadTab::Me:
      activity = makeUniqueNoThrow<WeReadMeActivity>(renderer, mappedInput);
      break;
    default:
      activity = makeUniqueNoThrow<WeReadShelfActivity>(renderer, mappedInput);
      break;
  }
  if (activity) replaceActivity(std::move(activity));
}

void ActivityManager::syncWeReadSession() {
  if (pendingAction != PendingAction::None || !currentActivity) return;
  // Deep sleep resets the chip; a book open at sleep reopens on wake.
  if (currentActivity->name == "Sleep") return;
  const bool inApp = weread::installed() && !grantedReaderOnStack() &&
      (currentActivity->isWeReadApp() || std::any_of(stackActivities.begin(), stackActivities.end(),
                                                     [](const auto& activity) { return activity->isWeReadApp(); }));
  if (inApp == WeReadSession::active()) return;
  if (inApp) {
    if (currentActivity->isReaderActivity() && static_cast<int32_t>(s_sessionDeferUntil - bobo::time::millis()) > 0 &&
        !static_cast<const ReaderActivity&>(*currentActivity).firstPageShown())
      return;
    WeReadSession::enter();
  } else {
    WeReadSession::leave();
  }
}

void ActivityManager::pushActivity(std::unique_ptr<Activity>&& activity) {
  mappedInput.resetHomeButtonInput();
  if (pendingActivity) {
    // Should never happen in practice
    LOG_ERR("ACT", "pendingActivity while pushActivity is not expected");
    pendingActivity.reset();
  }
  pendingActivity = std::move(activity);
  pendingAction = PendingAction::Push;
}

void ActivityManager::popActivity() {
  mappedInput.resetHomeButtonInput();
  if (pendingActivity) {
    // Should never happen in practice
    LOG_ERR("ACT", "pendingActivity while popActivity is not expected");
    pendingActivity.reset();
  }
  pendingAction = PendingAction::Pop;
}

bool ActivityManager::preventAutoSleep() const { return currentActivity && currentActivity->preventAutoSleep(); }

std::vector<std::string> ActivityManager::stackNames() const {
  std::vector<std::string> names;
  names.reserve(stackActivities.size() + 1);
  for (const auto& activity : stackActivities) names.push_back(activity->name);
  if (currentActivity) names.push_back(currentActivity->name);
  return names;
}

bool ActivityManager::isHomeVisible() const { return currentActivity && currentActivity->isHomeActivity(); }

bool ActivityManager::reservesPlaybackButtons() const {
  // Fence both sides of an ownership change (including a not-yet-visible
  // control center and a queued pop). Do not inspect or copy the stack.
  if (sleeping() || !currentActivity || pendingAction != PendingAction::None || pendingActivity ||
      followUpActivity_ || pendingMainTab_.load() != MainTab::None) return true;
  const auto& page = *currentActivity;
  return page.requiresExclusiveStorageLoop() || page.suppressesGlobalInput() || page.name == "FrontlightPanel" ||
         page.name == "ButtonRemap" || page.name == "AiAssistant";
}

bool ActivityManager::requiresExclusiveStorageLoop() const {
  return currentActivity && currentActivity->requiresExclusiveStorageLoop();
}

bool ActivityManager::isReaderActivity() const {
  return std::any_of(stackActivities.begin(), stackActivities.end(),
                     [](const auto& activity) { return activity->isReaderActivity(); }) ||
         (currentActivity && currentActivity->isReaderActivity());
}

const ReaderActivity* ActivityManager::grantedReaderOnStack() const {
  if (currentActivity && currentActivity->grantedReader()) return currentActivity->grantedReader();
  for (const auto& a : stackActivities) if (a && a->grantedReader()) return a->grantedReader();
  return nullptr;
}

LockScreen ActivityManager::lockScreen() const {
  // A picker/menu can cover a private book; its lock preference must not save the underlying page.
  if (const auto* reader = grantedReaderOnStack()) return reader->lockScreen();
  if (currentActivity) {
    const LockScreen own = currentActivity->lockScreen();
    if (own.kind != LockScreen::Kind::None) return own;
  }
  for (auto it = stackActivities.rbegin(); it != stackActivities.rend(); ++it) {
    const LockScreen own = (*it)->lockScreen();
    if (own.kind != LockScreen::Kind::None) return own;
  }
  return LockScreen::none();
}

bool ActivityManager::canShowSystemPrompt() const {
  if (!currentActivity || pendingActivity || pendingAction != PendingAction::None) return false;
  if (pendingMainTab_.load() != MainTab::None) return false;
  if (isReaderActivity() || currentActivity->requiresExclusiveStorageLoop() || currentActivity->preventAutoSleep())
    return false;
  return currentActivity->isHomeActivity() || currentActivity->mainTab() != MainTab::None;
}

bool ActivityManager::handleForcedRefresh() { return currentActivity && currentActivity->handleForcedRefresh(); }

bool ActivityManager::skipLoopDelay() const { return currentActivity && currentActivity->skipLoopDelay(); }

ScreenshotInfo ActivityManager::getScreenshotInfo() const {
  if (currentActivity) {
    return currentActivity->getScreenshotInfo();
  }
  return {};
}

void ActivityManager::requestUpdate(bool immediate) {
  if (immediate) {
    if (renderTaskHandle) {
      bobo::os::notify_increment(renderTaskHandle);
    }
  } else {
    // Deferring the update until current loop is finished
    // This is to avoid multiple updates being requested in the same loop
    requestedUpdate = true;
  }
}
void ActivityManager::requestUpdateAndWait() {
  if (!renderTaskHandle) {
    return;
  }

  // Atomic section to perform checks
  taskENTER_CRITICAL(&activityManagerSpinlock);
  auto currTaskHandler = bobo::os::current_task();
  auto mutexHolder = bobo::os::rmutex_holder(renderingMutex);
  bool isRenderTask = (currTaskHandler == renderTaskHandle);
  bool alreadyWaiting = (waitingTaskHandle != nullptr);
  bool holdingRenderLock = (mutexHolder == currTaskHandler);
  if (!alreadyWaiting && !isRenderTask && !holdingRenderLock) {
    waitingTaskHandle = currTaskHandler;
  }
  taskEXIT_CRITICAL(&activityManagerSpinlock);

  // Render task cannot call requestUpdateAndWait() or it will cause a deadlock
  assert(!isRenderTask && "Render task cannot call requestUpdateAndWait()");

  // There should never be the case where 2 tasks are waiting for a render at the same time
  assert(!alreadyWaiting && "Already waiting for a render to complete");

  // Cannot call while holding RenderLock or it will cause a deadlock
  assert(!holdingRenderLock && "Cannot call requestUpdateAndWait() while holding RenderLock");

  bobo::os::notify_increment(renderTaskHandle);
  bobo::os::notify_take(true, bobo::os::kForever);
}

// RenderLock

RenderLock::RenderLock(Mode mode) {
  isLocked = bobo::os::rmutex_lock(activityManager.renderingMutex, mode == Mode::Try ? bobo::os::kNoWait : bobo::os::kForever);
  assert((mode == Mode::Try || isLocked) && "Blocking render lock acquisition failed");
}

RenderLock::RenderLock(Activity&) : RenderLock(Mode::Blocking) {}

RenderLock::~RenderLock() {
  if (isLocked) {
    bobo::os::rmutex_unlock(activityManager.renderingMutex);
    isLocked = false;
  }
}

void RenderLock::unlock() {
  if (isLocked) {
    bobo::os::rmutex_unlock(activityManager.renderingMutex);
    isLocked = false;
  }
}

/**
 *
 * Checks if renderingMutex is busy.
 *
 * @return true if renderingMutex is busy, otherwise false.
 *
 */
bool RenderLock::peek() { return xQueuePeek(activityManager.renderingMutex, NULL, 0) != pdTRUE; };

bool ActivityManager::isReadingTextVisible() const {
  return currentActivity && currentActivity->isReadingTextVisible();
}

bool ActivityManager::allowsReadingSync() const {
  return currentActivity && !currentActivity->preventAutoSleep() &&
         (currentActivity->mainTab() != MainTab::None || currentActivity->wereadTab() != WeReadTab::None ||
          currentActivity->isReadingTextVisible());
}

// A lock that keeps RAM (see the header). Defined last in this file so that no line above moves
// (assert line numbers in the render task), and compiled only where the platform's lock keeps RAM
// (BOBO_LOCK_KEEPS_RAM=1: SiFli). ESP32 leaves it 0: the functions are not even compiled there, because their
// mere presence changed GCC's inlining of goToSleep(), loop() and others in this file (S3 object comparison).
#if defined(BOBO_LOCK_KEEPS_RAM) && BOBO_LOCK_KEEPS_RAM
namespace {
// lockKeepingStack(): the renderer's orientation of the screen the lock went over (wakeFromLock() restores it). Here,
// not a member: the define is set for the shared sources only, the header is read by the platform's own files too.
GfxRenderer::Orientation orientationUnderLock_ = GfxRenderer::Orientation::Portrait;
}  // namespace

void ActivityManager::lockKeepingStack(bool fromTimeout) {
  // As goToSleep(): the lock screen is drawn here and the panel goes to sleep right after, so wait out the render
  // task's frame and keep it off the panel until the wake.
  RenderLock lock;
  sleeping_.store(true);
  // The lock screen draws portrait; the screen in front is not entered again at the wake (a 横屏 reader would draw
  // its landscape page in portrait): wakeFromLock() puts its orientation back.
  orientationUnderLock_ = renderer.getOrientation();
  display.waitRefreshComplete();
  mappedInput.resetHomeButtonInput();
  followUpActivity_.reset();
  pendingActivity.reset();
  pendingAction = PendingAction::None;
  pendingMainTab_.store(MainTab::None);
  inputHead_ = inputCount_ = 0;
  MappedInputManager::endReplay();
  // The screen in front goes under the lock screen as a push would put it (no onExit).
  if (currentActivity) {
    if (lastRenderedActivity == currentActivity.get()) lastRenderedActivity = nullptr;
    stackActivities.push_back(std::move(currentActivity));
  }
  HeaderBackTapTarget::clear();
  HeaderActionTapTarget::clear();
  currentActivity = std::make_unique<SleepActivity>(renderer, mappedInput, fromTimeout);
  currentActivity->onEnter();
  if (HalDisplay::sleepSettleMs() == 0) display.parkIfIdle();
}

void ActivityManager::wakeFromLock() {
  {
    RenderLock lock;
    if (lockedKeepingStack()) {
      exitActivity(lock);  // the lock screen
      if (!stackActivities.empty()) {
        currentActivity = std::move(stackActivities.back());
        stackActivities.pop_back();
        renderer.setOrientation(orientationUnderLock_);  // as it was when the lock came
      }
    }
    // P6: the first frame after the wake is drawn even when it equals the last UI frame before the lock.
    renderer.beginUiFrame(false);
    renderer.endUiFrame();
    sleeping_.store(false);
  }
  if (!currentActivity) {
    goHome(true);
    return;
  }
  requestUpdate();
}

bool ActivityManager::lockedKeepingStack() const {
  return sleeping_.load() && currentActivity && currentActivity->name == "Sleep";
}
#endif  // BOBO_LOCK_KEEPS_RAM

// ---- The thumb-arc quick menu -------------------------------------------------------------------------------------------
// Defined last, with its includes, so that no line above moves: the asserts' line numbers in RenderLock (a hot
// path) and the render task stay as they were.
#include "components/ArcMenu.h"
#include "util/ArcMenuActivity.h"

ActivityManager::ArcMenuExit ActivityManager::arcMenuExit() const {
  // The arc quick menu puts back the pixels it covered (ArcMenuActivity::onExit): the screen below keeps its
  // frame and is not repainted. What was chosen in it runs once that screen is current again.
  ArcMenuExit leaving;
  if (currentActivity->name == "ArcMenu") {
    const auto& arc = static_cast<const ArcMenuActivity&>(*currentActivity);
    leaving.item = static_cast<int8_t>(arc.chosen());
    leaving.keepFrame = arc.restoresFrame();
  }
  return leaving;
}

bool ActivityManager::openArcMenu() {
  using Button = MappedInputManager::Button;
  // This pass's input first (every loop pass gets here; no allocation, no string compare until it matches): an arc
  // swipe from the holding side, or Up + Down together.
  arcmenu::Hand hand = arcmenu::Hand::Right;
  bool byKeys = false;
  int sx = 0, sy = 0, ex = 0, ey = 0;
  if (mappedInput.hasTouch() && mappedInput.wasSwipe(sx, sy, ex, ey) != MappedInputManager::SwipeDir::None &&
      arcmenu::recognize(sx, sy, ex, ey, bobo::input::lastTouchHeldMs(), renderer.getScreenWidth(),
                         renderer.getScreenHeight(), currentActivity->backEdgeFraction(), &hand)) {
    // The swipe's direction decides the hand.
  } else if (arcmenu::chord(mappedInput.wasPressed(Button::Up, false), mappedInput.wasPressed(Button::Down, false),
                            mappedInput.isPressed(Button::Up), mappedInput.isPressed(Button::Down),
                            mappedInput.getHeldTime()) &&
             !bobo::input::caps().aiKey) {
    // Up + Down only on boards without a dedicated AI key (Caps::aiKey; today the SiFli gyd7n6): the others reach
    // AI chat and the capsule with that key, and their Up / Down are the page keys.
    byKeys = true;
    hand = SETTINGS.arcMenuHand ? arcmenu::Hand::Left : arcmenu::Hand::Right;
  } else {
    return false;
  }
  if (pendingAction != PendingAction::None || pendingActivity || pendingMainTab_.load() != MainTab::None) return false;
  const Activity& page = *currentActivity;
  // Screens that own their swipes / keys opt out (Activity::allowsArcMenu) and keep this input; never over the lock
  // screen, the boot screen or a raw key capture.
  if (!page.allowsArcMenu() || page.requiresExclusiveStorageLoop() || page.name == "Sleep" || page.name == "Boot" ||
      page.name == "ButtonRemap")
    return false;
  auto menu = makeUniqueNoThrow<ArcMenuActivity>(renderer, mappedInput, hand, byKeys, currentActivity.get(),
                                                 requestedUpdate.load(), bobo::time::millis());
  if (!menu) {
    LOG_ERR("ACT", "OOM: arc menu");
    return false;
  }
  if (byKeys) {
    LOG_INF("ARC", "chord held=%lu ms", static_cast<unsigned long>(mappedInput.getHeldTime()));
    mappedInput.swallowRelease(Button::Up);
    mappedInput.swallowRelease(Button::Down);
  } else {
    LOG_INF("ARC", "swipe %d,%d -> %d,%d %lu ms", sx, sy, ex, ey,
            static_cast<unsigned long>(bobo::input::lastTouchHeldMs()));
  }
  haptic_feedback::touchAction();
  preemptVoiceKey(physicalAiKeyDown(mappedInput));
  pushActivity(std::move(menu));
  return true;
}

void ActivityManager::runArcMenuItem(const int8_t item) {
  switch (static_cast<arcmenu::Item>(item)) {
    case arcmenu::Item::Ai:
    case arcmenu::Item::Pet:
      // The AI key's short press on a tab screen, the same entry (the conversation / pet page / AI settings).
      voiceKeyPetTap_ = true;
      voiceKeyPrewarmed_ = false;
      voiceKeyShortPress();
      return;
    case arcmenu::Item::Capsule: {
      // The AI key's hold (handleVoiceKey), started by a tap: the recording runs until a tap or a key.
      namespace capsule = voice::capsule;
      if (capsule::canStart()) capsule::cancelUpload();
      const int64_t now = trustedtime::trustedNow();
      // Held as an Activity: a second unique_ptr<CapsuleRecordActivity> would change GCC's inlining in handleVoiceKey.
      // The menu has closed: currentActivity is the page it was opened over (a capsule's page: an addition).
      std::unique_ptr<Activity> page(new (std::nothrow) CapsuleRecordActivity(
          renderer, mappedInput, now > 0 ? now * 1000 : 0, true, currentActivity->capsuleRef(),
          currentActivity->capsuleTitle()));
      if (page)
        pushActivity(std::move(page));
      else
        LOG_ERR("ACT", "OOM: capsule page");
      return;
    }
    default:
      return;  // Refresh: the menu handed FULL_REFRESH to the repaint of the screen under it
  }
}
