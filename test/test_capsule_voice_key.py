"""Offline 闪念胶囊 (device part A) regressions: python3 -B test/test_capsule_voice_key.py -v

Compiles production code with host doubles only around it, for both screen
densities where geometry matters:
- the live raw front-key scan and ActivityManager tap/hold routing, driven frame
  by frame with BOBO_PET_HOME on (a tap opens the pet page) and off (2.6: a tap
  opens the conversation, or the AI settings without a service), PetEntry.h present;
- the real components/AiKeyAnchor.h against the verbatim GfxRenderer
  tapToLogical/getScreenWidth/getScreenHeight/getOrientedViewableTRBL and both
  boards' bezel insets;
- the real ai/CapsuleRecorder.cpp with VoiceAudio/OpusEnc/HalStorage/PsramTask/
  upload-queue doubles (the recording task runs on a pthread);
- the real activities/ai/CapsuleRecordActivity.cpp with a scripted recorder.
Uses a native C++20 compiler or the existing WSL Ubuntu one. No firmware build,
no device; temporary files stay under test/ and are removed.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

import test_apps_orb_layout as layout

ROOT = layout.ROOT
SRC = ROOT / "src"


def method(source, signature):
    """Extract the entire live function; ignore braces in comments and literals."""
    start = source.index(signature)
    masked = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                    lambda m: " " * len(m[0]), source, flags=re.S)
    opening = masked.index("{", start)
    depth = 0
    for end in range(opening, len(masked)):
        depth += (masked[end] == "{") - (masked[end] == "}")
        if depth == 0:
            return source[start:end + 1] + "\n"
    raise AssertionError(f"Unclosed method: {signature}")


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


# --------------------------------------------------------------------------
# AI key state machine: real ActivityManager methods, fake environment.
# --------------------------------------------------------------------------

KEY_STUBS = r"""
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "activities/MainTab.h"
#include "ai/CapsuleRecorder.h"

#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
#define LOG_ERR(...) ((void)0)

inline unsigned fakeClock = 1000;
inline unsigned millis() { return fakeClock; }
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
inline constexpr int eIncrement = 0;
inline void xTaskNotify(void*, int, int) {}
namespace bobo::os { inline void notify_increment(void*) {} }  // the same wake-up after the bobo-hal migration

struct GfxRenderer {
  int getScreenWidth() const { return 480; }
  int getScreenHeight() const { return 800; }
};
namespace MainTabBarHelper {
inline constexpr int TAB_BAR_HEIGHT = 76;
inline MainTab tabAt(int, int, const GfxRenderer&, MainTab) { return MainTab::None; }
}

// Physical Confirm (the AI key) with per-frame edges, the suppressed-release
// latch and the injection slots of the real MappedInputManager.
struct HalGPIO {
  enum : uint8_t { BTN_BACK, BTN_CONFIRM, BTN_LEFT, BTN_RIGHT };
  bool press = false;
  bool wasPressed(uint8_t b) const { return b == BTN_CONFIRM && press; }
};
namespace bobo::input {  // the same key codes after the bobo-hal input migration
inline constexpr uint8_t BTN_BACK = HalGPIO::BTN_BACK, BTN_CONFIRM = HalGPIO::BTN_CONFIRM, BTN_LEFT = HalGPIO::BTN_LEFT,
                         BTN_RIGHT = HalGPIO::BTN_RIGHT;
}
struct Settings { int aiVoiceRoute = 0, frontButtonConfirm = HalGPIO::BTN_CONFIRM; };
inline Settings SETTINGS;
namespace BoardConfig {
inline bool metalio = true;
inline bool isMetalioEInk4() { return metalio && !ui::kLargeScreen; }
inline bool isMetalioEInk4Plus() { return metalio && ui::kLargeScreen; }
}
struct MappedInputManager {
  HalGPIO gpio;
  bool boot = true, replay = false, powerConfirm = false;
  int getPressedFrontButton() const;
  bool replaying() const { return replay; }
  enum class Button { Back, Confirm };
  bool touch = true, held = false, pressEdge = false, releaseEdge = false, suppressed = false;
  bool homeConfirm = false;  // mapped Home-key Confirm: press and release in one frame
  bool topSwipe = false, tapped = false, longBack = false;
  int tapX = 0, tapY = 0, swipeReads = 0, tapReads = 0;
  static inline bool injectedPress = false, injectedRelease = false;
  static inline int injectPresses = 0, injectFeedbacks = 0, injectReleases = 0, replayEnds = 0, injectedTaps = 0;
  static void resetStatics() {
    injectedPress = injectedRelease = false;
    injectPresses = injectFeedbacks = injectReleases = replayEnds = injectedTaps = 0;
  }
  void frame(bool down) {
    pressEdge = down && !held;
    releaseEdge = !down && held;
    held = down;
    gpio.press = boot && pressEdge;
  }
  bool consumeSuppressedRelease() {
    if (!suppressed || !releaseEdge) return false;
    suppressed = false;
    return true;
  }
  // S3 (appcore): ActivityManager::loop sets the light-app back band first; no input effect.
  void setBackEdgeFraction(float) const {}
  void setBackEdges(float, bool) const {}  // and whether the right edge is Back too (lists); no input effect
  // API 8: ActivityManager::loop hands the front screen's key claim over every frame; none here.
  void setAppClaim(uint32_t, uint16_t, uint8_t) const {}
  bool wasLongPressed(Button, int) { return std::exchange(longBack, false); }
  bool wasHeaderBackLongPress() { return false; }
  bool home = false;
  bool wasHomeGesture() { return std::exchange(home, false); }
  bool hasTouch() const { return touch; }
  bool wasScreenTapped(int& x, int& y) {
    ++tapReads;
    if (!std::exchange(tapped, false)) return false;
    x = tapX;
    y = tapY;
    return true;
  }
  bool wasTopEdgeDownSwipe() {
    ++swipeReads;
    return std::exchange(topSwipe, false);
  }
  // BOOT (the AI key) is reserved and always reads as Confirm; another physical
  // key reads as Confirm only when the remap points Confirm at it.
  bool mappedConfirm() const { return boot || SETTINGS.frontButtonConfirm != HalGPIO::BTN_CONFIRM; }
  bool isPressed(Button b) const { return b == Button::Confirm && mappedConfirm() && held; }
  bool wasPressed(Button b) {
    if (b != Button::Confirm) return false;
    if (std::exchange(injectedPress, false)) return true;
    return !replay && ((mappedConfirm() && pressEdge) || homeConfirm || powerConfirm);
  }
  bool wasReleased(Button b) {
    if (b != Button::Confirm) return false;
    if (std::exchange(injectedRelease, false)) return true;
    return !replay && ((mappedConfirm() && releaseEdge) || homeConfirm || powerConfirm);
  }
  void swallowRelease(Button b) {
    if (b == Button::Confirm && held) suppressed = true;
  }
  static void injectTap(int, int) { ++injectedTaps; }
  static void injectButtonPress(Button, bool feedback = true) {
    injectedPress = true;
    ++injectPresses;
    if (feedback) ++injectFeedbacks;
  }
  static void injectButtonRelease(Button) {
    injectedRelease = true;
    ++injectReleases;
  }
  static void endReplay() {
    ++replayEnds;
    injectedPress = injectedRelease = false;
  }
};

namespace WeReadSession { inline bool activeFlag = false; inline bool active() { return activeFlag; } }
// The AI-key scenarios have no pending host reader request.
namespace bobo::svc {
struct IdleReader { bool queued() const { return false; } void dispatchResume() {} };
inline IdleReader& systemReader() { static IdleReader reader; return reader; }
}
namespace HeaderBackTapTarget { inline bool contains(int, int) { return false; } inline void clear() {} }
namespace HeaderActionTapTarget { inline bool contains(int, int) { return false; } inline void clear() {} }
namespace haptic_feedback {
inline int calls = 0, longCalls = 0;
inline void touchAction(bool longPress = false) { ++calls; if (longPress) ++longCalls; }
}
namespace trustedtime { inline int64_t now = 1700000000; inline int64_t trustedNow() { return now; } }
namespace voice {
struct VoiceAssistant { bool runningFlag = false; bool running() const { return runningFlag; } };
inline VoiceAssistant assistantState;
inline VoiceAssistant& assistant() { return assistantState; }
namespace capsule { void cancelUpload(); }  // CapsuleQueue.h (upload queue)
}
namespace fake {
inline bool supported = true, canStart = true, failAlloc = false;
inline int services = 0, prewarms = 0, cancelPrewarms = 0, cancelUploads = 0, canStartCalls = 0;
}
template <typename T, typename... Args>
std::unique_ptr<T> makeUniqueNoThrow(Args&&... args) {
  if (fake::failAlloc) return nullptr;
  return std::make_unique<T>(std::forward<Args>(args)...);
}

struct RenderLock {
  enum class Mode { Try };
  static inline bool available = true;
  explicit RenderLock(Mode) {}
  bool ownsLock() const { return available; }
  void unlock() {}
};
struct ActivityResult {};
struct ActivityManager;
struct Activity {
  static inline MappedInputManager* input = nullptr;
  static inline ActivityManager* owner = nullptr;
  MainTab tab;
  std::string name = "Page";
  bool reader = false, buffered = false, suppress = false, readsPress = true, readsRelease = true;
  bool ownsHold = false, exclusive = false, weRead = false;
  int loops = 0, presses = 0, releases = 0;
  ActivityResult result;
  std::function<void(ActivityResult)> resultHandler;
  explicit Activity(MainTab t = MainTab::None) : tab(t) {}
  virtual ~Activity() = default;
  bool requiresExclusiveStorageLoop() const { return exclusive; }
  float backEdgeFraction() const { return -1.0f; }  // S3 (appcore): SDK default band
  bool rightEdgeBack() const { return false; }
  bool isHomeActivity() const { return false; }
  bool keepsHome = false;
  bool handleHomeGesture() { return keepsHome; }
  bool buffersInputDuringRender() const { return buffered; }
  bool isWeReadApp() const { return weRead; }
  bool suppressesGlobalInput() const { return suppress; }
  bool ownsConfirmHold() const { return ownsHold; }
  bool ownsBackHold() const { return false; }  // the button-board keyboard's long 删除 (ui47)
  void buttonClaim(uint32_t&, uint16_t&, uint8_t&) const {}  // API 8: no page here borrows keys
  const char* capsule = nullptr;  // a capsule's page: the recording adds to it
  const char* capsuleRef() const { return capsule; }
  const char* capsuleName = nullptr;  // what the page calls it (追加到：…)
  const char* capsuleTitle() const { return capsuleName; }
  MainTab mainTab() const { return tab; }
  virtual void loop() {
    ++loops;
    if (readsPress && input->wasPressed(MappedInputManager::Button::Confirm)) ++presses;
    if (readsRelease && input->wasReleased(MappedInputManager::Button::Confirm)) ++releases;
  }
  void onEnter() {}
  void onExit() {}
};
struct FrontlightPanelActivity : Activity {
  FrontlightPanelActivity(GfxRenderer&, MappedInputManager&) { name = "FrontlightPanel"; }
};
struct AiAssistantActivity : Activity {
  enum class Entry : uint8_t { Default, Pet, Key };
  static inline int voiceKeys = 0;
  static inline Entry lastEntry = Entry::Default;
  AiAssistantActivity(GfxRenderer&, MappedInputManager&, Entry entry = Entry::Default) {
    name = "AiAssistant";
    lastEntry = entry;
  }
  void onVoiceKey() { ++voiceKeys; }
};
struct AiSettingsActivity : Activity {
  AiSettingsActivity(GfxRenderer&, MappedInputManager&) { name = "AiSettings"; }
};
// The capsule page polls the key and closes once it is up.
struct CapsuleRecordActivity : Activity {
  static inline int created = 0, recLoops = 0;
  static inline int64_t startedAt = -1;
  static inline std::string ref;  // the capsule the recording adds to ("" for a new one)
  static inline std::string refTitle;  // and what its page called it
  // latched: the arc menu's capsule, which never opens in this harness.
  CapsuleRecordActivity(GfxRenderer&, MappedInputManager&, int64_t startedAtUnixMs, bool = false,
                        const char* capsuleRef = nullptr, const char* capsuleTitle = nullptr) {
    name = "CapsuleRecord";
    suppress = true;
    startedAt = startedAtUnixMs;
    ref = capsuleRef ? capsuleRef : "";
    refTitle = capsuleTitle ? capsuleTitle : "";
    ++created;
  }
  void loop() override;
};
struct ActivityManager {
  enum class PendingAction { None, Push, Pop, Replace };
  enum class VoiceKey : uint8_t { Idle, Armed, Holding };
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  std::unique_ptr<Activity> currentActivity, pendingActivity, followUpActivity_;
  std::vector<std::unique_ptr<Activity>> stackActivities;
  std::atomic<MainTab> pendingMainTab_{MainTab::None};
  PendingAction pendingAction = PendingAction::None;
  MainTab weReadOrigin_ = MainTab::None;
  bool enteredFromReader_ = false;
  unsigned mainTabQueuedAt_ = 0;
  std::atomic<bool> requestedUpdate{false};
  void* renderTaskHandle = nullptr;
  int inputHead_ = 0, inputCount_ = 0, tabSwitches = 0, pushes = 0, pops = 0, homes = 0;
  VoiceKey voiceKey_ = VoiceKey::Idle;
  uint32_t voiceKeyAt_ = 0;
  bool voiceKeyPetTap_ = false;
  bool voiceKeyInjected_ = false, voiceKeyPrewarmed_ = false, voiceKeyHandoff_ = false;
  std::atomic<bool> sleeping_{false};  // API 8: no key claims while asleep
  ActivityManager(GfxRenderer& r, MappedInputManager& m) : renderer(r), mappedInput(m) {}
  bool isReaderActivity() const {
    for (const auto& page : stackActivities) if (page->reader) return true;
    return currentActivity && currentActivity->reader;
  }
  void goToMainTab(MainTab target) { ++tabSwitches; currentActivity->tab = target; }
  void goHome() {
    ++homes;
    pendingActivity = std::make_unique<Activity>(MainTab::Recent);
    pendingAction = PendingAction::Replace;
  }
  void pushActivity(std::unique_ptr<Activity>&& activity) {
    ++pushes;
    pendingActivity = std::move(activity);
    pendingAction = PendingAction::Push;
  }
  void popActivity() { ++pops; pendingAction = PendingAction::Pop; }
  void exitActivity(const RenderLock&) { currentActivity.reset(); }
  void requestUpdate() { requestedUpdate.store(true); }
  bool launchGrantedReader(bool) { std::abort(); }
  void syncWeReadSession() {}
  void dispatchBufferedInput() { currentActivity->loop(); }
  void loop();
  void preemptVoiceKey(bool);
  bool handleVoiceKey();
  void voiceKeyShortPress();
  // The thumb-arc quick menu (ARC-MENU): never opens in this harness; its pop-path hooks do nothing.
  Activity* lastRenderedActivity = nullptr;
  struct ArcMenuExit { int8_t item = -1; bool keepFrame = false; };
  bool openArcMenu() { return false; }
  ArcMenuExit arcMenuExit() const { return {}; }
  void runArcMenuItem(int8_t) {}
};
inline void CapsuleRecordActivity::loop() {
  ++recLoops;
  if (!input->isPressed(MappedInputManager::Button::Confirm)) owner->popActivity();
}
"""

PET_ENTRY = r"""
#pragma once
namespace pet {
inline int attempts = 0;
inline bool openPage(GfxRenderer&, MappedInputManager&) {
  ++attempts;
  if (fake::failAlloc) return false;
  auto page = std::make_unique<Activity>();
  page->name = "Pet";
  Activity::owner->pushActivity(std::move(page));
  return true;
}
}
"""

KEY_CHECK = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include "Stubs.h"
#include "KeyLoop.inc"

// Recorder and upload-queue doubles behind the real declarations.
namespace voice::capsule {
bool supported() { return fake::supported; }
Blocker blocker() { ++fake::canStartCalls; return fake::canStart ? Blocker::None : Blocker::QueueFull; }
void prewarm() { ++fake::prewarms; }
void cancelPrewarm() { ++fake::cancelPrewarms; }
void service() { ++fake::services; }
void cancelUpload() { ++fake::cancelUploads; }
}

using Button = MappedInputManager::Button;
using VK = ActivityManager::VoiceKey;
static_assert(voice::capsule::kHoldMs == 500);
static_assert(BOBO_HAS_PET_ENTRY == EXPECT_PET);

struct Scenario {
  GfxRenderer r;
  MappedInputManager input;
  ActivityManager manager{r, input};
  Activity* base;
  explicit Scenario(int route) {
    SETTINGS.aiVoiceRoute = route;
    SETTINGS.frontButtonConfirm = HalGPIO::BTN_CONFIRM;
    BoardConfig::metalio = true;
    fake::supported = fake::canStart = true;
    fake::failAlloc = false;
    fake::services = fake::prewarms = fake::cancelPrewarms = fake::cancelUploads = fake::canStartCalls = 0;
    haptic_feedback::calls = haptic_feedback::longCalls = 0;
    MappedInputManager::resetStatics();
    AiAssistantActivity::voiceKeys = 0;
    CapsuleRecordActivity::created = CapsuleRecordActivity::recLoops = 0;
    CapsuleRecordActivity::startedAt = -1;
    CapsuleRecordActivity::ref = "-";
    WeReadSession::activeFlag = false;
    voice::assistantState.runningFlag = false;
    RenderLock::available = true;
    Activity::input = &input;
    Activity::owner = &manager;
    manager.currentActivity = std::make_unique<Activity>(MainTab::Recent);
    base = manager.currentActivity.get();
  }
  void frame(bool down, unsigned ms = 10) {
    fakeClock += ms;
    input.frame(down);
    manager.loop();
    input.homeConfirm = input.powerConfirm = false;
  }
  const std::string& current() const { return manager.currentActivity->name; }
};

unsigned cases = 0;

void tapOpensChat() {
  for (bool chatStarts : {true, false}) {
    Scenario s(1);
    s.frame(true);
    assert(s.manager.voiceKey_ == VK::Armed && fake::prewarms == 0 && s.input.suppressed);
    assert(s.base->loops == 0 && s.manager.pushes == 0 && fake::canStartCalls == 0);
    for (int i = 0; i < 40; ++i) {
      s.frame(true);
      // The audio module wakes once the press has outlasted a tap, once.
      assert(fake::prewarms == (10u * (i + 1) >= voice::capsule::kPrewarmMs ? 1 : 0));
    }
    assert(s.manager.voiceKey_ == VK::Armed && s.manager.pushes == 0 && s.base->loops == 0);
    s.frame(false);  // decided on the release frame; no double-click window
    assert(s.manager.pushes == 1 && s.manager.pendingActivity->name == "AiAssistant");
    assert(s.manager.voiceKey_ == VK::Idle);
    s.frame(false);
    assert(s.current() == "AiAssistant" && fake::cancelPrewarms == 0);
    // The chat reuses the woken module; one that did not start gives it back.
    voice::assistantState.runningFlag = chatStarts;
    s.frame(false);
    s.frame(false);
    assert(fake::cancelPrewarms == (chatStarts ? 0 : 1) && fake::prewarms == 1);
    assert(haptic_feedback::calls == 0 && MappedInputManager::injectPresses == 0);
    assert(s.base->presses == 0 && s.base->releases == 0 && s.base->loops == 0);
    assert(CapsuleRecordActivity::created == 0 && fake::cancelUploads == 0);
    ++cases;
  }
  {
    // No sheet (out of memory): the woken module is released at once.
    Scenario s(1);
    for (int i = 0; i <= 20; ++i) s.frame(true);
    assert(fake::prewarms == 1);
    fake::failAlloc = true;
    s.frame(false);
    assert(s.manager.pushes == 0 && fake::cancelPrewarms == 1 && s.manager.voiceKey_ == VK::Idle);
    ++cases;
  }
}

void quickTapNeverWakes() {
  for (int route : {0, 1}) {
    Scenario s(route);
    s.frame(true);
    for (int i = 0; i < 13; ++i) s.frame(true);  // released after 140 ms
    s.frame(false);
    for (int i = 0; i < 6; ++i) s.frame(false);
    assert(fake::prewarms == 0 && fake::cancelPrewarms == 0 && s.manager.voiceKey_ == VK::Idle);
    // 2.6: without a service the tab's tap opens the AI settings, never the page's OK.
    assert(s.manager.pushes == 1 && s.current() == (route ? "AiAssistant" : "AiSettings"));
    assert(s.base->presses == 0 && s.base->releases == 0);
    ++cases;
  }
}

void tapKeepsConfirm() {
  for (bool readsPress : {true, false}) for (bool buffered : {false, true}) {
    Scenario s(0);
    s.base->tab = MainTab::None;  // a list or dialog: the tap is its OK (tabs: pet page / chat)
    s.base->readsPress = readsPress;
    s.base->buffered = buffered;
    s.frame(true);
    assert(s.manager.voiceKey_ == VK::Armed && fake::prewarms == 0 && fake::canStartCalls == 1);
    assert(s.base->loops == 0);
    for (int i = 0; i < 20; ++i) s.frame(true);
    assert(fake::prewarms == 1);
    s.frame(false);
    assert(s.base->loops == 1 && s.base->presses == (readsPress ? 1 : 0) && s.base->releases == 1);
    assert(MappedInputManager::injectPresses == 1 && MappedInputManager::injectFeedbacks == 0);
    assert(MappedInputManager::injectReleases == 1 && fake::cancelPrewarms == 1);
    for (int i = 0; i < 20; ++i) s.frame(false);
    // An unread injected press is dropped, never mistaken for a new key press.
    assert(fake::prewarms == 1 && MappedInputManager::injectPresses == 1 && s.base->loops == 21);
    assert(s.base->presses == (readsPress ? 1 : 0) && s.base->releases == 1);
    assert(!MappedInputManager::injectedPress && !MappedInputManager::injectedRelease);
    assert(haptic_feedback::calls == 0 && s.manager.pushes == 0 && s.manager.voiceKey_ == VK::Idle);
    ++cases;
  }
}

void holdRecords() {
  for (int route : {0, 1}) {
    Scenario s(route);
    s.frame(true);
    unsigned held = 0;
    while (s.manager.pushes == 0) {
      s.frame(true);
      held += 10;
      assert(held <= 600);
    }
    assert(held == 500 && s.manager.pendingActivity->name == "CapsuleRecord");
    assert(haptic_feedback::calls == 0 && fake::cancelUploads == 1);
    assert(CapsuleRecordActivity::created == 1 && CapsuleRecordActivity::startedAt == 1700000000LL * 1000);
    assert(CapsuleRecordActivity::ref.empty());  // a page that is not a capsule's: a new capsule
    assert(s.manager.voiceKey_ == VK::Holding && s.base->loops == 0);
    s.frame(true);
    assert(s.current() == "CapsuleRecord");
    // Control-center tap and swipe stay off while recording; nothing reads them.
    s.input.topSwipe = s.input.tapped = true;
    s.input.tapX = 200;
    s.input.tapY = 10;
    const int swipes = s.input.swipeReads, taps = s.input.tapReads;
    for (int i = 0; i < 100; ++i) s.frame(true);
    assert(s.manager.pushes == 1 && s.input.swipeReads == swipes && s.input.tapReads == taps);
    assert(s.input.topSwipe && s.input.tapped && CapsuleRecordActivity::recLoops == 100);
    assert(s.manager.voiceKey_ == VK::Holding && fake::prewarms == 1);
    s.input.topSwipe = s.input.tapped = false;  // the double latches them; real edges last one frame
    s.frame(false);  // swallowed release frame
    assert(CapsuleRecordActivity::recLoops == 100 && s.current() == "CapsuleRecord");
    s.frame(false);  // the page sees the key up and closes
    assert(s.manager.pops == 1 && s.manager.currentActivity.get() == s.base);
    s.frame(false);
    assert(s.manager.voiceKey_ == VK::Idle);
    assert(haptic_feedback::calls == 0 && s.base->presses == 0 && s.base->releases == 0);
    assert(MappedInputManager::injectPresses == 0 && AiAssistantActivity::voiceKeys == 0);
    s.frame(true);  // the next press arms again
    assert(s.manager.voiceKey_ == VK::Armed && fake::prewarms == 1);
    for (int i = 0; i < 15; ++i) s.frame(true);
    assert(fake::prewarms == 2);
    ++cases;
  }
  {
    // Long Back still goes home while recording.
    Scenario s(0);
    for (int i = 0; i <= 52; ++i) s.frame(true);
    assert(s.current() == "CapsuleRecord");
    s.input.longBack = true;
    s.frame(true);
    assert(s.manager.homes == 1);
    s.frame(true);
    assert(s.current() == "Page" && s.manager.currentActivity->tab == MainTab::Recent);
    s.frame(false);  // its release is still swallowed
    s.frame(false);
    assert(s.manager.voiceKey_ == VK::Idle && s.manager.currentActivity->presses == 0);
    assert(s.manager.currentActivity->releases == 0);
    ++cases;
  }
  {
    // On a capsule's page (胶囊仓 capsule, BoBo's conversation) the hold adds to that capsule.
    Scenario s(0);
    s.base->capsule = "0f8e7d6c-5b4a-4321-8fed-cba987654321";
    s.base->capsuleName = "设计一个抛硬币的应用";
    for (int i = 0; i <= 52; ++i) s.frame(true);
    assert(s.current() == "CapsuleRecord" && CapsuleRecordActivity::created == 1);
    assert(CapsuleRecordActivity::ref == "0f8e7d6c-5b4a-4321-8fed-cba987654321");
    assert(CapsuleRecordActivity::refTitle == "设计一个抛硬币的应用");  // 追加到：<标题>
    ++cases;
  }
}

void instantPaths() {
  {
    Scenario s(1);
    s.manager.currentActivity = std::make_unique<AiAssistantActivity>(s.r, s.input);
    s.frame(true);
    assert(AiAssistantActivity::voiceKeys == 1 && s.input.suppressed && fake::prewarms == 0);
    assert(s.manager.voiceKey_ == VK::Idle && s.manager.currentActivity->loops == 0);
    s.frame(false);
    s.frame(false);
    assert(AiAssistantActivity::voiceKeys == 1 && s.manager.currentActivity->releases == 0);
    ++cases;
  }
  for (bool running : {true, false}) {
    Scenario s(1);
    voice::assistantState.runningFlag = running;
    if (BOBO_HAS_PET_ENTRY && !running) continue;
    fake::supported = running;  // legacy key-only build: instant sheet
    s.frame(true);
    assert(s.manager.pushes == 1 && s.manager.pendingActivity->name == "AiAssistant");
    assert(fake::prewarms == 0 && s.manager.voiceKey_ == VK::Idle && haptic_feedback::calls == 0);
    ++cases;
  }
  {
    // Without a route the sheet's Confirm is its own.
    Scenario s(0);
    s.manager.currentActivity = std::make_unique<AiAssistantActivity>(s.r, s.input);
    s.frame(true);
    assert(s.manager.currentActivity->presses == 1 && AiAssistantActivity::voiceKeys == 0);
    assert(fake::prewarms == 0 && fake::canStartCalls == 0 && !s.input.suppressed);
    ++cases;
  }
}

void passThrough() {
  enum Case { WeRead, Reader, NoTouch, Unsupported, ChatRunning, Blocked, BlockedUnread };
  for (int c = WeRead; c <= BlockedUnread; ++c) for (int route : {0, 1}) {
    if (route && (c == Unsupported || c == ChatRunning || c == Blocked || c == BlockedUnread)) continue;
    Scenario s(route);
    WeReadSession::activeFlag = c == WeRead;
    s.base->reader = c == Reader;
    s.input.touch = c != NoTouch;
    fake::supported = c != Unsupported;
    voice::assistantState.runningFlag = c == ChatRunning;
    fake::canStart = c != Blocked && c != BlockedUnread;
    if (c == Unsupported || c == Blocked || c == BlockedUnread)
      s.base->tab = MainTab::None;  // a list: a tab takes the tap as the AI key's
    s.base->readsPress = c != BlockedUnread;
    s.frame(true);
    assert(s.base->loops == 1 && s.base->presses == (c == BlockedUnread ? 0 : 1) && !s.input.suppressed);
    assert(s.manager.voiceKey_ == VK::Idle && fake::prewarms == 0 && s.manager.pushes == 0);
    s.frame(false);
    assert(s.base->releases == 1);
    for (int i = 0; i < 5; ++i) s.frame(false);
    assert(s.base->presses == (c == BlockedUnread ? 0 : 1) && fake::prewarms == 0 && s.manager.pushes == 0);
    assert(MappedInputManager::injectFeedbacks == 0 && !MappedInputManager::injectedPress);
    assert(haptic_feedback::calls == 0);
    ++cases;
  }
}

void nonAiConfirm() {
  for (int route : {0, 1, 2}) for (int source = 0; source < 7; ++source) {
    if (source == 4) continue;  // BOOT stays the AI key under a remap (remappedAiKeyStillRoutes)
    Scenario s(route);
    if (source == 0) s.input.homeConfirm = true;
    if (source == 1) s.input.powerConfirm = true;
    if (source == 2) { MappedInputManager::injectedPress = MappedInputManager::injectedRelease = true; }
    if (source == 3 || source == 4) SETTINGS.frontButtonConfirm = 2;
    if (source == 3) s.input.boot = false;  // other physical button now means OK
    // source 4: BOOT itself now has a different role
    if (source == 5) BoardConfig::metalio = false;  // shared OK/Power or generic OK
    if (source == 6) {
      s.input.replay = true;
      MappedInputManager::injectedPress = MappedInputManager::injectedRelease = true;
    }
    bool down = source >= 3;
    s.frame(down);
    if (down) { s.frame(true, 600); s.frame(false); }
    int expectedOk = source == 4 ? 0 : 1;
    assert(s.base->presses == expectedOk && s.base->releases == expectedOk && !s.input.suppressed);
    assert(s.manager.voiceKey_ == VK::Idle && s.manager.pushes == 0 && fake::prewarms == 0);
    assert(MappedInputManager::injectPresses == 0 && MappedInputManager::injectReleases == 0);
    ++cases;
  }
}

// A front-button remap that points Confirm elsewhere does not take the
// dedicated AI key away: every outcome matches the default map.
void remappedAiKeyStillRoutes() {
  for (int route : {0, 1, 2}) for (unsigned hold : {30u, 700u}) {
    int pushes[2] = {};
    std::string top[2];
    VK state[2] = {};
    for (int remap = 0; remap < 2; ++remap) {
      Scenario s(route);
      if (remap) SETTINGS.frontButtonConfirm = 2;
      s.frame(true);
      for (unsigned t = 10; t < hold; t += 10) s.frame(true);
      s.frame(false);
      s.frame(false);
      pushes[remap] = s.manager.pushes;
      top[remap] = s.manager.pendingActivity ? s.manager.pendingActivity->name : s.current();
      state[remap] = s.manager.voiceKey_;
    }
    assert(pushes[0] == pushes[1] && top[0] == top[1] && state[0] == state[1]);
    // A hold is the capsule; a tap on the tab is the pet page, the chat or (2.6, no
    // service) the AI settings.
    const int expected = 1;
    assert(pushes[1] == expected);
    ++cases;
  }
}

void navigationEndsArming() {
  Scenario s(1);
  s.frame(true);
  for (int i = 0; i < 20; ++i) s.frame(true);
  assert(s.manager.voiceKey_ == VK::Armed && fake::prewarms == 1);
  s.manager.pendingMainTab_.store(MainTab::Tasks);
  s.frame(true);
  assert(s.manager.voiceKey_ == VK::Idle && fake::cancelPrewarms == 1 && s.manager.tabSwitches == 1);
  for (int i = 0; i < 70; ++i) s.frame(true);
  assert(s.manager.pushes == 0 && CapsuleRecordActivity::created == 0 && haptic_feedback::calls == 0);
  s.frame(false);
  s.frame(false);
  assert(s.manager.pushes == 0 && s.base->releases == 0);
  ++cases;
}

void confirmHoldPages() {
  // A screen with its own Confirm hold gets the key untouched, with or without a
  // service (S8 and 2.6 alike): no chat, no capsule, no pet page.
  for (int route : {0, 1, 2}) {
    Scenario s(route);
    s.base->ownsHold = true;
    s.frame(true);
    assert(s.base->loops == 1 && s.base->presses == 1 && !s.input.suppressed && fake::prewarms == 0);
    for (int i = 0; i < 80; ++i) s.frame(true);
    assert(s.base->loops == 81 && s.manager.pushes == 0 && CapsuleRecordActivity::created == 0);
    s.frame(false);
    assert(s.base->loops == 82 && s.base->releases == 1 && s.manager.voiceKey_ == VK::Idle);
    assert(fake::canStartCalls == 0 && haptic_feedback::calls == 0 && MappedInputManager::injectPresses == 0);
    ++cases;
  }
}

void blockedHoldExplains() {
  // route != 0 arms without canStart(); a blocked hold opens the page silently.
  Scenario s(1);
  fake::canStart = false;
  for (int i = 0; i <= 51; ++i) s.frame(true);
  assert(s.manager.pushes == 1 && CapsuleRecordActivity::created == 1);
  assert(haptic_feedback::calls == 0 && fake::cancelUploads == 0);
  ++cases;
}

void protectedPages() {
  enum { Exclusive, Suppresses, ReaderUnder, WeReadEntering, Remap };
  for (int page = Exclusive; page <= Remap; ++page) {
    Scenario s(1);
    s.base->exclusive = page == Exclusive;
    s.base->suppress = page == Suppresses;
    s.base->weRead = page == WeReadEntering;  // before the session is active
    if (page == ReaderUnder) {
      auto reader = std::make_unique<Activity>(); reader->reader = true;
      s.manager.stackActivities.push_back(std::move(reader));
    }
    if (page == Remap) s.base->name = "ButtonRemap";
    s.frame(true); s.frame(true, 650); s.frame(false);
    assert(s.manager.pushes == 0 && s.base->presses == 1 && s.base->releases == 1);
    assert(fake::prewarms == 0 && (page != Exclusive || fake::services == 0));
    ++cases;
  }
}

void navigationRaces() {
  using Action = ActivityManager::PendingAction;
  for (auto action : {Action::Push, Action::Replace, Action::Pop}) {
    Scenario s(2);
    s.manager.currentActivity = std::make_unique<AiAssistantActivity>(s.r, s.input);
    if (action != Action::Pop) s.manager.pendingActivity = std::make_unique<Activity>();
    auto* target = s.manager.pendingActivity.get();
    s.manager.pendingAction = action;
    RenderLock::available = false;
    s.frame(true);
    if (action == Action::Pop) {
      assert(AiAssistantActivity::voiceKeys == 1 && s.manager.pendingAction == Action::None);
    } else {
      assert(AiAssistantActivity::voiceKeys == 0 && s.manager.pendingActivity.get() == target);
      assert(s.manager.pendingAction == action);
      RenderLock::available = true;
      s.frame(true); s.frame(false);
      assert(s.manager.currentActivity.get() == target && target->releases == 0);
    }
    assert(s.manager.pushes == 0 && fake::prewarms == 0);
    ++cases;
  }
  {
    // A control-center/tab switch replaced the queued capsule before onEnter.
    Scenario s(1);
    s.frame(true); s.frame(true, 500);
    assert(s.manager.pendingActivity->name == "CapsuleRecord" && fake::prewarms == 1);
    s.manager.pendingActivity = std::make_unique<Activity>();
    s.manager.pendingAction = Action::Replace;
    s.frame(true); s.frame(false); s.frame(false);
    assert(fake::cancelPrewarms == 1 && s.manager.currentActivity->releases == 0);
    ++cases;
  }
  {
    // Home handled in place (no pendingAction): do not turn the stolen up
    // frame into a delayed pet/voice/OK on the next pass.
    Scenario s(2);
    s.base->keepsHome = true;
    s.frame(true); s.frame(true, 160); s.input.home = true;
    s.frame(false); s.frame(false);
    assert(s.manager.voiceKey_ == VK::Idle && fake::cancelPrewarms == 1 && s.manager.pushes == 0);
    assert(s.base->presses == 0 && s.base->releases == 0);
    ++cases;
  }
  for (bool releaseOnSwitch : {false, true}) {
    Scenario s(0);
    s.frame(true); s.frame(true, 160);
    s.manager.pushActivity(std::make_unique<Activity>());
    s.frame(!releaseOnSwitch); s.frame(false); s.frame(false);
    assert(s.manager.pushes == 1 && s.current() == "Page" && s.manager.currentActivity->releases == 0);
    assert(s.manager.voiceKey_ == VK::Idle && fake::cancelPrewarms == 1);
    ++cases;
  }
  {
    Scenario s(1);
    s.manager.currentActivity = std::make_unique<AiAssistantActivity>(s.r, s.input);
    s.manager.pendingMainTab_ = MainTab::Apps;
    s.frame(true);
    assert(s.manager.tabSwitches == 1 && AiAssistantActivity::voiceKeys == 0);
    ++cases;
  }
}

#if !BOBO_HAS_PET_ENTRY
void chatTaps() {
  // Without the pet home (BOBO_PET_HOME 0): a tap on a tab screen, or on the
  // onboarding's key demo, opens what the pet page's 对话 opened: the current service's
  // conversation (Entry::Key, which asks the one-time BoBo question) or, with no service,
  // the AI settings. Two fast taps (the second down before the push commits, or while the
  // renderer delays it) open it once, with no orphan OK.
  using Entry = AiAssistantActivity::Entry;
  for (int route : {0, 1, 2}) for (int timing : {0, 1}) for (bool guide : {false, true}) {
    Scenario s(route);
    if (guide) {
      s.base->tab = MainTab::None;
      s.base->name = "Onboarding";
    }
    const std::string page = route ? "AiAssistant" : "AiSettings";
    AiAssistantActivity::lastEntry = Entry::Default;
    fake::canStart = route != 0;  // no service / full queue must not gate the tap
    s.frame(true); s.frame(false);
    assert(s.manager.pendingActivity && s.manager.pendingActivity->name == page && s.manager.pushes == 1);
    assert(AiAssistantActivity::lastEntry == (route ? Entry::Key : Entry::Default));
    if (timing == 1) RenderLock::available = false;
    s.frame(true); s.frame(false);
    RenderLock::available = true;
    s.frame(false, 750);
    assert(s.current() == page && s.manager.pushes == 1 && AiAssistantActivity::voiceKeys == 0);
    assert(s.manager.currentActivity->presses == 0 && s.manager.currentActivity->releases == 0);
    assert(s.base->presses == 0 && s.base->releases == 0 && s.manager.voiceKey_ == VK::Idle);
    assert(fake::prewarms == 0 && fake::cancelUploads == 0 && CapsuleRecordActivity::created == 0);
    assert(MappedInputManager::injectPresses == 0 && MappedInputManager::injectReleases == 0);
    ++cases;
  }
  for (int route : {0, 1, 2}) {
    // Once it is up, the next tap is that page's: the chat's 再按 AI 键结束 (onVoiceKey),
    // or the AI settings list's OK.
    Scenario s(route);
    s.frame(true); s.frame(false); s.frame(false);
    assert(s.current() == (route ? "AiAssistant" : "AiSettings"));
    s.frame(true); s.frame(false); s.frame(false);
    if (route)
      assert(AiAssistantActivity::voiceKeys == 1 && s.manager.currentActivity->presses == 0);
    else
      assert(s.manager.currentActivity->presses == 1 && s.manager.currentActivity->releases == 1);
    assert(s.manager.pushes == 1 && s.base->presses == 0 && s.base->releases == 0);
    ++cases;
  }
  for (int route : {0, 2}) for (bool fail : {false, true}) {
    // A tap held past the prewarm: the chat takes the woken module over; the settings
    // page, or a failed allocation, gives it back at once.
    Scenario s(route);
    s.frame(true); s.frame(true, 499); fake::failAlloc = fail; s.frame(false); s.frame(false);
    assert(fake::prewarms == 1 && fake::cancelPrewarms == (route && !fail ? 0 : 1));
    assert(s.manager.pushes == (fail ? 0 : 1) && CapsuleRecordActivity::created == 0);
    assert(s.base->presses == 0 && s.base->releases == 0 && s.manager.voiceKey_ == VK::Idle);
    ++cases;
  }
  for (int route : {0, 1}) {
    // A key-only build (no capsule hold to tell apart): the tap's page opens at once.
    Scenario s(route);
    fake::supported = false;
    s.frame(true);
    assert(s.manager.pushes == 1 && s.manager.pendingActivity->name == (route ? "AiAssistant" : "AiSettings"));
    assert(fake::prewarms == 0 && s.manager.voiceKey_ == VK::Idle && s.base->presses == 0);
    ++cases;
  }
  for (int route : {0, 1, 2}) {
    // A list or dialog: the tap is the page's OK whatever the service.
    Scenario s(route);
    s.base->tab = MainTab::None;
    s.frame(true); s.frame(true, 180); s.frame(false);
    assert(s.base->presses == 1 && s.base->releases == 1 && s.manager.pushes == 0);
    assert(fake::prewarms == 1 && fake::prewarms == fake::cancelPrewarms);
    assert(s.manager.voiceKey_ == VK::Idle && MappedInputManager::injectFeedbacks == 0);
    ++cases;
  }
}
#endif

#if BOBO_HAS_PET_ENTRY
void petTaps() {
  // Two fast physical taps: second down before the push commits, while the
  // renderer delays it, or after Pet is visible. No timer, sheet or orphan OK.
  for (int route : {0, 1, 2}) for (int timing : {0, 1, 2}) {
    Scenario s(route);
    const int before = pet::attempts;
    fake::canStart = route != 0;  // no service / full queue must not gate a local tap
    s.frame(true); s.frame(false);
    assert(s.manager.pendingActivity && s.manager.pendingActivity->name == "Pet" && pet::attempts == before + 1);
    if (timing == 1) RenderLock::available = false;
    if (timing == 2) s.frame(false);
    s.frame(true); s.frame(false);
    RenderLock::available = true;
    s.frame(false, 750);
    assert(s.current() == "Pet" && s.manager.pushes == 1 && pet::attempts == before + 1);
    assert(s.manager.currentActivity->presses == 0 && s.manager.currentActivity->releases == 0);
    assert(s.base->presses == 0 && s.base->releases == 0 && s.manager.voiceKey_ == VK::Idle);
    assert(fake::prewarms == 0 && fake::cancelUploads == 0 && CapsuleRecordActivity::created == 0);
    assert(AiAssistantActivity::voiceKeys == 0 && MappedInputManager::injectReleases == 0);
    // A *new hold* on Pet is still a local capsule.
    s.frame(true); s.frame(true, 499); assert(s.manager.pushes == 1);
    s.frame(true, 1); assert(CapsuleRecordActivity::created == 1);
    ++cases;
  }
  {
    // The sheet just popped to Pet; its worker is still tearing down. A quick
    // BOOT here is not the Talk button and must not push a fresh sheet.
    Scenario s(2);
    s.base->name = "Pet";
    voice::assistantState.runningFlag = true;
    s.frame(true); s.frame(false);
    assert(s.manager.pushes == 0 && s.base->presses == 0 && s.base->releases == 0);
    assert(fake::prewarms == 0 && CapsuleRecordActivity::created == 0);
    ++cases;
  }
  for (bool fail : {false, true}) {
    Scenario s(2);
    s.frame(true); s.frame(true, 499); fake::failAlloc = fail; s.frame(false);
    assert(fake::prewarms == 1 && fake::cancelPrewarms == 1);
    assert(s.manager.pushes == (fail ? 0 : 1) && CapsuleRecordActivity::created == 0);
    assert(s.base->presses == 0 && s.base->releases == 0 && s.manager.voiceKey_ == VK::Idle);
    ++cases;
  }
  for (int route : {0, 1, 2}) for (bool ownsHold : {false, true}) {
    Scenario s(route);
    s.base->tab = MainTab::None; s.base->ownsHold = ownsHold; // list / keyboard or Wi-Fi
    s.frame(true); s.frame(true, ownsHold ? 750 : 180); s.frame(false);
    assert(s.base->presses == 1 && s.base->releases == 1 && s.manager.pushes == 0);
    assert(fake::prewarms == (ownsHold ? 0 : 1) && fake::prewarms == fake::cancelPrewarms);
    assert(s.manager.voiceKey_ == VK::Idle && MappedInputManager::injectFeedbacks == 0);
    ++cases;
  }
  {
    Scenario s(0);
    fake::supported = false;
    s.frame(true); s.frame(false); s.frame(false);
    assert(s.current() == "Pet" && fake::prewarms == 0 && s.manager.pushes == 1);
    ++cases;
  }
}
#endif

int main() {
#if BOBO_HAS_PET_ENTRY
  petTaps();
#else
  chatTaps();
  tapOpensChat();
  quickTapNeverWakes();
#endif
  tapKeepsConfirm();
  confirmHoldPages();
  holdRecords();
  instantPaths();
  passThrough();
  nonAiConfirm();
  remappedAiKeyStillRoutes();
  navigationEndsArming();
  blockedHoldExplains();
  protectedPages();
  navigationRaces();
  std::printf("%s real ActivityManager::loop + handleVoiceKey: %u AI-key scenarios; tap/hold/instant/pass-through/same-frame/navigation/Confirm-hold pages, prewarm only past 150 ms, no buzz from the key itself\n",
              ui::kLargeScreen ? "S31" : "S3", cases);
}
"""

# --------------------------------------------------------------------------
# AiKeyAnchor + bubble geometry against the real renderer transforms.
# --------------------------------------------------------------------------

RENDERER = r"""
#pragma once
#include <cstdint>
#include <cstdlib>
#include "BoardGeometry.h"
namespace BoardConfig {
struct ViewableInsets { int top = 0, right = 0, bottom = 0, left = 0; };
struct Profile { ViewableInsets viewableInsets; };
inline Profile ACTIVE;
}
namespace bobo::display {  // <bobo/panel_driver.h> as the ESP32 backend defines it
using ViewableInsets = BoardConfig::ViewableInsets;
inline const ViewableInsets& viewableInsets() { return BoardConfig::ACTIVE.viewableInsets; }
}
#include <cstring>
#include <string>
struct HalDisplay { enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH }; };
// The real orientation transforms (RendererMethods.inc) over a board's panel.
class GfxRenderer {
 public:
  enum Orientation { Portrait, LandscapeClockwise, PortraitInverted, LandscapeCounterClockwise };
  GfxRenderer(int o, bool large)
      : orientation(static_cast<Orientation>(o)), panelWidth(screenSizes[large][1]), panelHeight(screenSizes[large][0]) {
    const auto& i = portraitInsets[large];
    BoardConfig::ACTIVE.viewableInsets = {i[0], i[1], i[2], i[3]};
  }
  Orientation getOrientation() const { return orientation; }
  uint16_t getDisplayWidth() const { return panelWidth; }
  uint16_t getDisplayHeight() const { return panelHeight; }
  int getScreenWidth() const;
  int getScreenHeight() const;
  void tapToLogical(float nx, float ny, int& outX, int& outY) const;
  void getOrientedViewableTRBL(int* outTop, int* outRight, int* outBottom, int* outLeft) const;
  // The camera prompt and an addition's 追加到 label use these in CapsuleRecordActivity; the text drawn is kept.
  int getTextWidth(int, const char* s) const { return 10 * static_cast<int>(std::strlen(s)); }
  int getLineHeight(int) const { return 24; }
  std::string truncatedText(int, const char* s, int) const { return s; }
  mutable std::string lastText;
  mutable int texts = 0;
  void drawText(int, int, int, const char* s) const {
    ++texts;
    lastText = s;
  }
  void fillRect(int, int, int, int, bool) const { std::abort(); }
  void drawRoundedRect(int, int, int, int, int, int, bool) const {}
  mutable int displays = 0, lastRefresh = -1;
  void displayBuffer(HalDisplay::RefreshMode mode = HalDisplay::FAST_REFRESH) const { ++displays; lastRefresh = mode; }

 private:
  Orientation orientation;
  uint16_t panelWidth, panelHeight;
};
#include "RendererMethods.inc"
"""

RECT = r"""
#pragma once
struct Rect {
  int x;
  int y;
  int width;
  int height;
  explicit Rect(int x = 0, int y = 0, int width = 0, int height = 0) : x(x), y(y), width(width), height(height) {}
};
"""

ANCHOR_CHECK = r"""
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <new>
#include "components/AiKeyAnchor.h"

static unsigned allocations = 0;
void* operator new(std::size_t n) { ++allocations; if (void* p = std::malloc(n)) return p; std::abort(); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using Edge = AiKeyAnchor::Edge;
bool contains(const Rect& a, const Rect& b) {
  return b.x >= a.x && b.y >= a.y && b.x + b.width <= a.x + a.width && b.y + b.height <= a.y + a.height;
}
bool same(const Rect& a, const Rect& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

int main() {
  static_assert(aikey::kBubbleHeight == ui::pick(40, 52) && aikey::kBubbleMinLength == ui::pick(64, 80));
  static_assert(aikey::kEdgeGap >= aikey::kHalo);
  const unsigned before = allocations;
  unsigned parity = 0, samples = 0;
  int minBars = 1000, maxLen = 0;
  for (int o = 0; o < 4; ++o) {
    GfxRenderer r(o, ui::kLargeScreen);
    const int panelW = r.getDisplayWidth(), panelH = r.getDisplayHeight();
    // Upper part of the portrait screen's right edge: ~30% along the panel's top edge.
    assert(kAiKeyPhysicalY == 0 && kAiKeyPhysicalX * 10 >= panelW * 2 && kAiKeyPhysicalX * 10 <= panelW * 4);
    for (int px = 0; px < panelW; px += (px + 7 < panelW || px == panelW - 1) ? 7 : panelW - 1 - px) {
      for (int py = 0; py < panelH; py += (py + 5 < panelH || py == panelH - 1) ? 5 : panelH - 1 - py) {
        int ax = 0, ay = 0, tx = 0, ty = 0;
        aikey::physicalToLogical(r, px, py, ax, ay);
        r.tapToLogical((px + 0.5f) / panelW, (py + 0.5f) / panelH, tx, ty);
        assert(ax == tx && ay == ty);
        ++parity;
        if (py == panelH - 1) break;
      }
      if (px == panelW - 1) break;
    }
    const AiKeyAnchor a = aiKeyAnchor(r);
    static constexpr Edge expected[] = {Edge::Right, Edge::Bottom, Edge::Left, Edge::Top};
    assert(a.edge == expected[o]);
    int kx = 0, ky = 0;
    aikey::physicalToLogical(r, kAiKeyPhysicalX, kAiKeyPhysicalY, kx, ky);
    const bool side = aikey::alongSide(a.edge);
    assert(a.along == (side ? ky : kx));
    int top = 0, right = 0, bottom = 0, left = 0;
    r.getOrientedViewableTRBL(&top, &right, &bottom, &left);
    const Rect view{left, top, r.getScreenWidth() - left - right, r.getScreenHeight() - top - bottom};
    const int step = side ? aikey::kBarPitch : 2 * aikey::kBarPitch;
    const int longest = (view.width - 2 * aikey::kEdgeGap) * aikey::kBubbleMaxPercent / 100;
    Rect prev;
    int prevBars = 0;
    for (uint32_t ms = 0; ms <= 70000; ms += 50) {
      const Rect bubble = aikey::bubbleRect(r, a, ms);
      const Rect halo{bubble.x - aikey::kHalo, bubble.y - aikey::kHalo, bubble.width + 2 * aikey::kHalo,
                      bubble.height + 2 * aikey::kHalo};
      assert(contains(view, halo));
      assert(bubble.height == aikey::kBubbleHeight && bubble.width == aikey::bubbleLength(r, a, ms));
      assert((bubble.width - aikey::kBubbleMinLength) % step == 0);
      // At the key: flush with its edge, centred on it along the edge.
      switch (a.edge) {
        case Edge::Right: assert(bubble.x + bubble.width == view.x + view.width - aikey::kEdgeGap); break;
        case Edge::Left: assert(bubble.x == view.x + aikey::kEdgeGap); break;
        case Edge::Top: assert(bubble.y == view.y + aikey::kEdgeGap); break;
        case Edge::Bottom: assert(bubble.y + bubble.height == view.y + view.height - aikey::kEdgeGap); break;
      }
      // Centred on the key along its edge unless that would leave the viewable
      // area; then pinned to the area's end with the key still under the bubble.
      const int lo = side ? bubble.y : bubble.x, len = side ? bubble.height : bubble.width;
      const int lim0 = (side ? view.y : view.x) + aikey::kEdgeGap;
      const int lim1 = (side ? view.y + view.height : view.x + view.width) - aikey::kEdgeGap;
      if (lo != lim0 && lo + len != lim1) assert(std::abs(lo + len / 2 - a.along) <= 1);
      else assert(lo <= a.along && a.along <= lo + len);
      // Only ever grows: every frame covers the previous one.
      if (ms) assert(contains(bubble, prev) && bubble.width >= prev.width);
      int count = 0;
      Rect bar, other, old;
      for (; aikey::bubbleBar(bubble, a.edge, count, bar); ++count) {
        assert(bar.width == aikey::kBarWidth && bar.height >= aikey::kBarWidth);
        assert(bar.x >= bubble.x + bubble.height / 2 && bar.x + bar.width <= bubble.x + bubble.width - bubble.height / 2);
        assert(bar.y >= bubble.y + aikey::kBarInsetY && bar.y + bar.height <= bubble.y + bubble.height - aikey::kBarInsetY);
        for (int j = 0; j < count; ++j) {
          assert(aikey::bubbleBar(bubble, a.edge, j, other));
          assert(std::abs(other.x - bar.x) >= aikey::kBarPitch);
        }
        // Fixed silhouette: a bar keeps its place and height as the bubble grows.
        // (Top/Bottom bars sit around the bubble's centre, which moves once it is pinned.)
        const bool centred = prev.x + prev.width / 2 == bubble.x + bubble.width / 2;
        if (ms && (side || centred) && aikey::bubbleBar(prev, a.edge, count, old)) assert(same(old, bar));
      }
      assert(count >= 3 && count >= prevBars);
      minBars = std::min(minBars, count);
      prev = bubble;
      prevBars = count;
      ++samples;
    }
    assert(aikey::bubbleLength(r, a, 0) == aikey::kBubbleMinLength);
    const int full = aikey::bubbleLength(r, a, 60000);
    assert(full <= longest && full > longest - step && aikey::bubbleLength(r, a, 70000) == full);
    maxLen = std::max(maxLen, full);
  }
  assert(allocations == before);
  std::printf("%s AiKeyAnchor: tapToLogical parity on %u panel points; edges R/B/L/T over 4 orientations; %u bubble frames in the viewable area, growing only, bars fixed (min %d bars, max %d px); no allocations\n",
              ui::kLargeScreen ? "S31" : "S3", parity, samples, minBars, maxLen);
}
"""

# --------------------------------------------------------------------------
# CapsuleRecorder with audio / codec / SD / task / upload-queue doubles.
# --------------------------------------------------------------------------

REC_SYS = {
    "Arduino.h": "#pragma once\n#include <cstdint>\nuint32_t millis();\nvoid delay(uint32_t ms);\n",
    "Logging.h": "#pragma once\n#define LOG_INF(...) ((void)0)\n#define LOG_DBG(...) ((void)0)\n#define LOG_ERR(...) ((void)0)\n",
    "esp_random.h": "#pragma once\n#include <cstdint>\nuint32_t esp_random();\n",
    "esp_heap_caps.h": r"""
#pragma once
#include <cstddef>
#include <cstdint>
#define MALLOC_CAP_SPIRAM (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)
void* heap_caps_malloc(size_t size, uint32_t caps);
void heap_caps_free(void* p);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_largest_free_block(uint32_t caps);
""",
    "HalStorage.h": r"""
#pragma once
#include <cstddef>
#include <cstdint>
class HalFile {
 public:
  size_t write(const uint8_t* data, size_t count);
  bool close();
  int slot = -1;
};
class HalStorage {
 public:
  bool ready() const;
  bool ensureDirectoryExists(const char* path);
  bool openFileForWrite(const char* moduleName, const char* path, HalFile& file);
  bool remove(const char* path);
  bool rename(const char* oldPath, const char* newPath);
  static HalStorage& getInstance();
};
#define Storage HalStorage::getInstance()
""",
}

REC_LOCAL = {
    "VoiceAudio.h": r"""
#pragma once
#include <cstddef>
#include <cstdint>
namespace voice {
class VoiceAudio {
 public:
  static constexpr uint32_t kSampleRate = 16000;
  static bool supported();
  static bool hasMic() { return supported(); }  // DEVICES: a board without a microphone records nothing
  enum class Purpose : uint8_t { Playback, Chat, SystemPlayback };
  bool prepare(Purpose);
  bool begin(Purpose);
  void end();
  void setCapture(bool on);
  size_t readMic(int16_t* dst, size_t maxSamples, uint32_t timeoutMs);
  void flushMic();
};
VoiceAudio& voiceAudio();
}
""",
    "OpusCodec.h": r"""
#pragma once
#include <cstddef>
#include <cstdint>
namespace voice {
class OpusEnc {
 public:
  ~OpusEnc() { end(); }
  bool begin(uint32_t sampleRate);
  void end();
  int encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t cap);
  bool setBitrate(int bitsPerSecond);
};
}
""",
    "PsramTask.h": r"""
#pragma once
#include <cstdint>
#include <bobo/os.h>  // bobo::os::Core (PsramTask is portable)
namespace voice {
using TaskFunction_t = void (*)(void*);
class PsramTask {
 public:
  explicit PsramTask(uint32_t stackBytes) : stackBytes_(stackBytes) {}
  void* start(TaskFunction_t fn, const char* name, void* arg, unsigned priority, bobo::os::Core core);
  [[noreturn]] static void finish();
  void release() {}  // BoBoLite gives the internal stack back between runs
  const uint32_t stackBytes_;
};
}
""",
    "VoiceAssistant.h": r"""
#pragma once
#include <atomic>
namespace voice {
struct VoiceAssistant {
  std::atomic<bool> runningFlag{false};
  bool running() const { return runningFlag; }
};
VoiceAssistant& assistant();
}
""",
}

# The upload queue's interface (src/ai/CapsuleQueue.h, owned by the upload
# work); its real header is compiled instead whenever it is present.
QUEUE_STUB = r"""
#pragma once
namespace voice::capsule {
constexpr const char* kDir = "/.bobo/capsules";
constexpr int kMaxPending = 50;
void kick();
void cancelUpload();
bool uploading();
int pendingCount();
bool busy();
}
"""

REC_CHECK = r"""
#include "PlaybackFocus.h"
namespace voice::playbackFocus { bool acquire() { return true; } }
#include <pthread.h>
#include <setjmp.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <thread>

#include <Arduino.h>
#include <HalStorage.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#include "CapsuleQueue.h"
#include "CapsuleRecorder.h"
#include "OpusCodec.h"
#include "PsramTask.h"
#include "VoiceAssistant.h"
#include "VoiceAudio.h"

std::atomic<unsigned long> newCalls{0}, capsMallocs{0};
void* operator new(std::size_t n) { ++newCalls; if (void* p = std::malloc(n ? n : 1)) return p; std::abort(); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

static const auto t0 = std::chrono::steady_clock::now();
uint32_t millis() {
  return static_cast<uint32_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}
void delay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
// bobo::time on this fake clock, defined here: CapsuleRecorder.cpp no longer includes <Arduino.h>.
namespace bobo::time {
unsigned long millis() { return ::millis(); }
void delay(uint32_t ms) { ::delay(ms); }
}  // namespace bobo::time
uint32_t esp_random() { return 0xC0FFEE42u; }

static pthread_t mainThread;
static bool onMain() { return pthread_equal(pthread_self(), mainThread); }

namespace heap {
std::atomic<size_t> internalFree{200 * 1024}, internalBlock{100 * 1024};
std::atomic<size_t> taskFree{0};  // non-zero: what the recording task sees
std::atomic<bool> failPsram{false};
}
void* heap_caps_malloc(size_t n, uint32_t) { ++capsMallocs; return heap::failPsram ? nullptr : std::malloc(n); }
void heap_caps_free(void* p) { std::free(p); }
size_t heap_caps_get_free_size(uint32_t) { return !onMain() && heap::taskFree ? heap::taskFree.load() : heap::internalFree.load(); }
size_t heap_caps_get_largest_free_block(uint32_t) { return heap::internalBlock; }
// CapsuleRecorder allocates through bobo-hal (declared on the PC by lib/bobo-hal/host): the same doubles.
#include <bobo/mem.h>
namespace bobo::mem {
void* alloc(size_t n, uint32_t caps) { return heap_caps_malloc(n, caps); }
void free(void* p) { heap_caps_free(p); }
size_t free_size(uint32_t caps) { return heap_caps_get_free_size(caps); }
size_t largest_free_block(uint32_t caps) { return heap_caps_get_largest_free_block(caps); }
}

// SD card: fixed slots, no allocation on the write path.
namespace fs {
constexpr int kSlots = 4;
constexpr size_t kCap = 1 << 20;
struct Entry { bool used = false, open = false; char path[128] = {}; size_t size = 0; uint8_t data[kCap]; };
Entry entries[kSlots];
std::mutex lock;
bool ready = true, failOpen = false, failRename = false;
long failWriteAfter = -1;
int opens = 0, renames = 0, removes = 0, renameWhileOpen = 0, writes = 0, finalWrites = 0;
size_t biggestWrite = 0, smallestFullWrite = SIZE_MAX, lastWrite = 0;
int find(const char* path) {
  for (int i = 0; i < kSlots; ++i) if (entries[i].used && std::strcmp(entries[i].path, path) == 0) return i;
  return -1;
}
int count() { int n = 0; for (auto& e : entries) n += e.used; return n; }
const Entry* only() {
  const Entry* found = nullptr;
  for (auto& e : entries) if (e.used) { assert(!found); found = &e; }
  return found;
}
void reset() {
  std::lock_guard<std::mutex> g(lock);
  for (auto& e : entries) { e.used = e.open = false; e.size = 0; e.path[0] = 0; }
  ready = true; failOpen = failRename = false; failWriteAfter = -1;
  opens = renames = removes = renameWhileOpen = writes = 0;
  biggestWrite = lastWrite = 0; smallestFullWrite = SIZE_MAX;
}
}
bool HalStorage::ready() const { return fs::ready; }
bool HalStorage::ensureDirectoryExists(const char* path) { return std::strcmp(path, "/.bobo/capsules") == 0; }
bool HalStorage::openFileForWrite(const char*, const char* path, HalFile& file) {
  std::lock_guard<std::mutex> g(fs::lock);
  ++fs::opens;
  if (fs::failOpen) return false;
  int slot = fs::find(path);
  for (int i = 0; slot < 0 && i < fs::kSlots; ++i) if (!fs::entries[i].used) slot = i;
  assert(slot >= 0);
  auto& e = fs::entries[slot];
  e.used = e.open = true;
  e.size = 0;
  std::snprintf(e.path, sizeof(e.path), "%s", path);
  file.slot = slot;
  return true;
}
bool HalStorage::remove(const char* path) {
  std::lock_guard<std::mutex> g(fs::lock);
  const int slot = fs::find(path);
  if (slot < 0) return false;
  assert(!fs::entries[slot].open);
  fs::entries[slot].used = false;
  ++fs::removes;
  return true;
}
bool HalStorage::rename(const char* from, const char* to) {
  std::lock_guard<std::mutex> g(fs::lock);
  const int slot = fs::find(from);
  if (slot < 0 || fs::failRename) return false;
  if (fs::entries[slot].open) ++fs::renameWhileOpen;
  std::snprintf(fs::entries[slot].path, sizeof(fs::entries[slot].path), "%s", to);
  ++fs::renames;
  return true;
}
HalStorage& HalStorage::getInstance() { static HalStorage storage; return storage; }
size_t HalFile::write(const uint8_t* data, size_t count) {
  std::lock_guard<std::mutex> g(fs::lock);
  if (slot < 0) return 0;
  auto& e = fs::entries[slot];
  if (fs::failWriteAfter >= 0 && e.size + count > static_cast<size_t>(fs::failWriteAfter)) return 0;
  if (e.size + count > fs::kCap) return 0;
  std::memcpy(e.data + e.size, data, count);
  e.size += count;
  ++fs::writes;
  fs::biggestWrite = std::max(fs::biggestWrite, count);
  if (fs::lastWrite) fs::smallestFullWrite = std::min(fs::smallestFullWrite, fs::lastWrite);
  fs::lastWrite = count;
  return count;
}
bool HalFile::close() {
  std::lock_guard<std::mutex> g(fs::lock);
  if (slot >= 0) fs::entries[slot].open = false;
  slot = -1;
  return true;
}

// Microphone: synthesised samples (index & 0x7fff), queued only while capture is on.
namespace mic {
std::atomic<bool> supported{true}, capture{false}, active{false}, beginFails{false};
std::atomic<uint64_t> produced{0}, consumed{0};
std::atomic<int> prepares{0}, begins{0}, ends{0}, mainEnds{0}, flushes{0}, captureOns{0};
pthread_t beginThread, endThread;
void feed(uint64_t samples) { if (capture) produced += samples; }
void feedFrames(int frames) { for (int f = 0; f < frames; ++f) { feed(160); feed(160); } }
bool drained(uint32_t ms) {
  const uint32_t start = millis();
  while (consumed != produced) { if (millis() - start > ms) return false; delay(1); }
  return true;
}
}
namespace voice {
bool VoiceAudio::supported() { return mic::supported; }
bool VoiceAudio::prepare(Purpose purpose) { assert(purpose == Purpose::Chat); ++mic::prepares; return true; }
bool VoiceAudio::begin(Purpose purpose) {
  assert(purpose == Purpose::Chat);
  ++mic::begins;
  mic::beginThread = pthread_self();
  if (mic::beginFails) return false;
  delay(5);
  mic::active = true;
  return true;
}
void VoiceAudio::end() {
  ++mic::ends;
  if (onMain()) ++mic::mainEnds;
  if (mic::active) mic::endThread = pthread_self();
  mic::active = mic::capture = false;
}
void VoiceAudio::setCapture(bool on) { mic::capture = on; mic::captureOns += on; }
size_t VoiceAudio::readMic(int16_t* dst, size_t maxSamples, uint32_t timeoutMs) {
  const uint32_t start = millis();
  for (;;) {
    const uint64_t c = mic::consumed, p = mic::produced;
    if (p > c) {
      const size_t n = static_cast<size_t>(std::min<uint64_t>(maxSamples, p - c));
      for (size_t i = 0; i < n; ++i) dst[i] = static_cast<int16_t>((c + i) & 0x7fff);
      mic::consumed = c + n;
      return n;
    }
    if (millis() - start >= timeoutMs) return 0;
    delay(1);
  }
}
void VoiceAudio::flushMic() { ++mic::flushes; mic::consumed = mic::produced.load(); }
VoiceAudio& voiceAudio() { static VoiceAudio audio; return audio; }

// Encoder: packet = frame counter, first PCM sample, filler; 3..202 bytes.
}
namespace opus { std::atomic<int> begins{0}, encodes{0}, bitrate{0}, sampleRate{0}, badSamples{0}; std::atomic<bool> failBegin{false}; }
namespace voice {
bool OpusEnc::begin(uint32_t sampleRate) { ++opus::begins; opus::sampleRate = static_cast<int>(sampleRate); return !opus::failBegin; }
void OpusEnc::end() {}
bool OpusEnc::setBitrate(int bitsPerSecond) { opus::bitrate = bitsPerSecond; return true; }
int OpusEnc::encode(const int16_t* pcm, size_t samples, uint8_t* out, size_t cap) {
  const int frame = opus::encodes++;
  if (samples != 320) ++opus::badSamples;
  const int n = 3 + (frame * 37) % 200;
  if (static_cast<size_t>(n) > cap) return -1;
  out[0] = static_cast<uint8_t>(frame);
  out[1] = static_cast<uint8_t>(pcm[0]);
  out[2] = static_cast<uint8_t>(static_cast<uint16_t>(pcm[0]) >> 8);
  for (int i = 3; i < n; ++i) out[i] = 0xA5;
  return n;
}

// Recording task on a pthread; finish() jumps back to the thread's entry.
}
namespace task { std::atomic<int> starts{0}; std::atomic<bool> fail{false}, holdEntry{false}; uint32_t stack = 0; const char* name = nullptr; unsigned priority = 0; int core = -1; }
namespace {
struct Trampoline { voice::TaskFunction_t fn; void* arg; };
thread_local jmp_buf* exitPoint = nullptr;
Trampoline launch;
void* threadEntry(void* p) {
  const Trampoline t = *static_cast<Trampoline*>(p);
  task::holdEntry.wait(true);  // deterministic stop-before-record window when armed
  jmp_buf env;
  exitPoint = &env;
  if (setjmp(env) == 0) t.fn(t.arg);
  return nullptr;
}
}
namespace voice {
void* PsramTask::start(TaskFunction_t fn, const char* name, void* arg, unsigned priority, bobo::os::Core core) {
  ++task::starts;
  task::stack = stackBytes_;
  task::name = name;
  task::priority = priority;
  task::core = static_cast<int>(core);
  if (task::fail) return nullptr;
  launch = {fn, arg};
  pthread_t thread;
  if (pthread_create(&thread, nullptr, threadEntry, &launch) != 0) return nullptr;
  pthread_detach(thread);
  return &launch;
}
void PsramTask::finish() { longjmp(*exitPoint, 1); }
VoiceAssistant& assistant() { static VoiceAssistant a; return a; }
}

// Upload queue: must only ever be called on the main task.
namespace queue { std::atomic<int> kicks{0}, offMain{0}, pending{0}; std::atomic<bool> uploading{false}; }
namespace voice::capsule {
void kick() { queue::offMain += !onMain(); ++queue::kicks; }
void cancelUpload() {}
bool uploading() { queue::offMain += !onMain(); return queue::uploading; }
int pendingCount() { queue::offMain += !onMain(); return queue::pending; }
}

using namespace voice::capsule;

bool waitFor(Status s, uint32_t ms) {
  const uint32_t start = millis();
  while (status() != s) { if (millis() - start > ms) return false; delay(1); }
  return true;
}
void resetAll() {
  assert(!busy());
  service();  // a kick left by the previous case
  fs::reset();
  mic::supported = true; mic::capture = mic::active = mic::beginFails = false;
  mic::produced = mic::consumed = 0;
  mic::prepares = mic::begins = mic::ends = mic::mainEnds = mic::flushes = mic::captureOns = 0;
  opus::begins = opus::encodes = opus::bitrate = opus::sampleRate = opus::badSamples = 0;
  opus::failBegin = false;
  task::fail = false;
  heap::internalFree = 200 * 1024; heap::internalBlock = 100 * 1024; heap::taskFree = 0; heap::failPsram = false;
  queue::kicks = 0; queue::pending = 0; queue::uploading = false;
  voice::assistant().runningFlag = false;
}
uint32_t le(const uint8_t* p, int bytes) { uint32_t v = 0; for (int i = bytes - 1; i >= 0; --i) v = v << 8 | p[i]; return v; }
void verifyFile(const fs::Entry& e, int frames) {
  assert(!e.open && e.size >= 12 && std::memcmp(e.data, "BCP1", 4) == 0);
  assert(le(e.data + 4, 4) == 16000 && le(e.data + 8, 2) == 1 && le(e.data + 10, 2) == 20);
  size_t pos = 12;
  int f = 0;
  while (pos < e.size) {
    const size_t n = le(e.data + pos, 2);
    pos += 2;
    assert(n == static_cast<size_t>(3 + (f * 37) % 200) && pos + n <= e.size);
    assert(e.data[pos] == static_cast<uint8_t>(f));
    // Consecutive 20 ms frames: none dropped, split or repeated, drained tail included.
    assert(le(e.data + pos + 1, 2) == static_cast<uint32_t>((f * 320) & 0x7fff));
    for (size_t i = 3; i < n; ++i) assert(e.data[pos + i] == 0xA5);
    pos += n;
    ++f;
  }
  assert(pos == e.size && f == frames);
}
Status record(int frames, int64_t startedAt = 1700000000123LL, const char* ref = nullptr) {
  assert(start(startedAt, ref) == Blocker::None);
  assert(waitFor(Status::Recording, 3000));
  mic::feedFrames(frames);
  assert(mic::drained(3000));
  stop();
  assert(waitIdle(5000));
  return status();
}

unsigned cases = 0;

void savesAndNames() {
  resetAll();
  assert(start(1700000000123LL) == Blocker::None);
  assert(busy() && (status() == Status::Starting || status() == Status::Ready));
  assert(task::stack == 16 * 1024 && std::strcmp(task::name, "capsule_rec") == 0 && task::priority == 5 && task::core == 0);
  // Ready (the page buzzes) comes first; capture only after the buzz has rung.
  assert(waitFor(Status::Ready, 3000));
  const uint32_t readyAt = millis();
  assert(mic::begins == 1 && !mic::capture && mic::captureOns == 0);
  assert(waitFor(Status::Recording, 3000) && millis() - readyAt >= 100);
  assert(mic::begins == 1 && mic::capture && opus::bitrate == 16000 && opus::sampleRate == 16000);
  {
    const fs::Entry* part = fs::only();
    assert(part && part->open && std::strcmp(part->path, "/.bobo/capsules/1700000000123-c0ffee42.part") == 0);
  }
  const unsigned long news = newCalls, caps = capsMallocs;
  const int opens = fs::opens;
  mic::feedFrames(75);
  assert(mic::drained(3000));
  delay(20);
  // The capture loop allocates nothing: no new, no heap_caps_malloc, no file opens.
  assert(newCalls == news && capsMallocs == caps && fs::opens == opens);
  assert(waitIdle(30) == false && busy());
  stop();
  stop();
  assert(waitIdle(5000) && !busy() && status() == Status::Saved && failure() == Blocker::None);
  stop();
  assert(status() == Status::Saved);
  const fs::Entry* saved = fs::only();
  assert(saved && std::strcmp(saved->path, "/.bobo/capsules/1700000000123-1500-c0ffee42.bcap") == 0);
  verifyFile(*saved, 75);
  assert(fs::renameWhileOpen == 0 && fs::renames == 1 && fs::removes == 0);
  assert(fs::writes >= 3 && fs::biggestWrite <= 4096 && fs::smallestFullWrite > 3000);
  assert(mic::begins == 1 && mic::ends >= 1 && mic::mainEnds == 0 && !mic::active && !mic::capture);
  assert(pthread_equal(mic::beginThread, mic::endThread) && !pthread_equal(mic::beginThread, mainThread));
  assert(opus::badSamples == 0 && opus::encodes == 75);
  assert(queue::kicks == 0);
  service();
  assert(queue::kicks == 1);
  service();
  assert(queue::kicks == 1);
  ++cases;
}

void minimumAndMaximum() {
  struct { int frames; Status expected; const char* name; } cases_[] = {
      {25, Status::TooShort, nullptr}, {49, Status::TooShort, nullptr},
      {50, Status::Saved, "/.bobo/capsules/1700000000123-1000-c0ffee42.bcap"}};
  for (const auto& c : cases_) {
    resetAll();
    assert(record(c.frames) == c.expected);
    if (c.name) {
      assert(fs::count() == 1 && std::strcmp(fs::only()->path, c.name) == 0);
      verifyFile(*fs::only(), c.frames);
    } else {
      assert(fs::count() == 0 && fs::removes == 1 && opus::encodes == c.frames);
      service();
      assert(queue::kicks == 0);
    }
    ++cases;
  }
  // Released while the buzz rings: capture never starts.
  resetAll();
  assert(start(1700000000123LL) == Blocker::None && waitFor(Status::Ready, 3000));
  stop();
  assert(waitIdle(5000) && status() == Status::TooShort && mic::captureOns == 0 && fs::count() == 0);
  ++cases;
  // Released before capture started: nothing recorded, nothing kept. Only a
  // transferred prewarm belongs to this worker before its first begin().
  auto stopBeforeEntry = [] {
    task::holdEntry = true;
    assert(start(1700000000123LL) == Blocker::None);
    stop();
    task::holdEntry = false;
    task::holdEntry.notify_one();
  };
  resetAll();
  prewarm();
  stopBeforeEntry();
  assert(waitIdle(5000) && status() == Status::TooShort && fs::count() == 0 && mic::ends >= 1 && !mic::active);
  assert(mic::prepares == 1 && mic::begins == 0 && mic::ends == 1 && mic::mainEnds == 0);
  ++cases;
  resetAll();
  stopBeforeEntry();
  assert(waitIdle(5000) && status() == Status::TooShort && fs::count() == 0 && !mic::active);
  assert(mic::prepares == 0 && mic::begins == 0 && mic::ends == 0);
  ++cases;
  // Held past kMaxMs: the recording ends itself at exactly 60 s.
  resetAll();
  assert(start(1700000000123LL) == Blocker::None && waitFor(Status::Recording, 3000));
  mic::feedFrames(3050);
  assert(waitIdle(10000) && status() == Status::Saved);
  assert(std::strcmp(fs::only()->path, "/.bobo/capsules/1700000000123-60000-c0ffee42.bcap") == 0);
  verifyFile(*fs::only(), 3000);
  ++cases;
  // Clock unknown, and a timestamp beyond 2^53.
  for (const auto& t : {std::pair<int64_t, const char*>{0, "/.bobo/capsules/0-1000-c0ffee42.bcap"},
                        {9007199254740993LL, "/.bobo/capsules/9007199254740993-1000-c0ffee42.bcap"}}) {
    resetAll();
    assert(record(50, t.first) == Status::Saved && std::strcmp(fs::only()->path, t.second) == 0);
    ++cases;
  }
}

void blockers() {
  resetAll();
  assert(blocker() == Blocker::None && canStart());
  mic::supported = false;
  assert(blocker() == Blocker::Unsupported);
  mic::supported = true;
  voice::assistant().runningFlag = true;
  const int starts = task::starts;
  assert(blocker() == Blocker::MicBusy && start(1) == Blocker::MicBusy && task::starts == starts);
  voice::assistant().runningFlag = false;
  fs::ready = false;
  assert(blocker() == Blocker::NoStorage);
  fs::ready = true;
  queue::pending = 50;
  assert(blocker() == Blocker::QueueFull);
  queue::pending = 49;
  assert(blocker() == Blocker::None);
  heap::internalFree = 20 * 1024;
  assert(blocker() == Blocker::LowMemory);
  queue::uploading = true;  // an upload waiting for its reply keeps its TLS RAM
  assert(blocker() == Blocker::LowMemory && start(4) == Blocker::LowMemory && task::starts == starts);
  queue::uploading = false;
  heap::internalFree = 200 * 1024;
  heap::internalBlock = 4 * 1024;
  assert(blocker() == Blocker::LowMemory);
  heap::internalBlock = 100 * 1024;
  // A second start leaves the running recording alone.
  assert(start(5) == Blocker::None && waitFor(Status::Recording, 3000));
  assert(blocker() == Blocker::MicBusy && start(6) == Blocker::MicBusy && status() == Status::Recording);
  mic::feedFrames(50);
  assert(mic::drained(3000));
  stop();
  assert(waitIdle(5000) && status() == Status::Saved);
  assert(std::strcmp(fs::only()->path, "/.bobo/capsules/5-1000-c0ffee42.bcap") == 0);
  ++cases;
}

void uploadRunning() {
  // An upload in flight neither delays nor blocks a recording the RAM allows.
  resetAll();
  queue::uploading = true;
  const uint32_t t = millis();
  assert(start(7) == Blocker::None);
  assert(waitFor(Status::Recording, 3000) && millis() - t < 1000);
  mic::feedFrames(50);
  assert(mic::drained(3000));
  stop();
  assert(waitIdle(5000) && status() == Status::Saved);
  service();
  assert(queue::kicks == 1);
  // RAM gone between start() and the task (an upload still holding TLS): a clean failure.
  resetAll();
  heap::taskFree = 20 * 1024;
  assert(start(9) == Blocker::None);
  assert(waitIdle(5000) && status() == Status::Failed && failure() == Blocker::LowMemory);
  assert(mic::begins == 0 && fs::opens == 0 && fs::count() == 0);
  assert(queue::offMain == 0);
  ++cases;
}

void failures() {
  resetAll();
  mic::beginFails = true;
  assert(start(1) == Blocker::None && waitIdle(5000));
  assert(status() == Status::Failed && failure() == Blocker::Failed && fs::count() == 0 && fs::removes == 1);
  resetAll();
  fs::failOpen = true;
  assert(start(1) == Blocker::None && waitIdle(5000));
  assert(status() == Status::Failed && failure() == Blocker::NoStorage && mic::begins == 0);
  resetAll();
  fs::failWriteAfter = 5000;
  assert(start(1) == Blocker::None && waitFor(Status::Recording, 3000));
  mic::feedFrames(200);
  assert(waitIdle(5000) && status() == Status::Failed && failure() == Blocker::Failed && fs::count() == 0);
  assert(!mic::active && !mic::capture);
  resetAll();
  fs::failRename = true;
  assert(record(60) == Status::Failed && failure() == Blocker::NoStorage && fs::count() == 0);
  service();
  assert(queue::kicks == 0);
  resetAll();
  heap::failPsram = true;
  assert(start(1) == Blocker::None && waitIdle(5000));
  assert(status() == Status::Failed && failure() == Blocker::LowMemory && mic::begins == 0 && fs::opens == 0);
  resetAll();
  opus::failBegin = true;
  assert(start(1) == Blocker::None && waitIdle(5000) && failure() == Blocker::LowMemory);
  resetAll();
  task::fail = true;
  assert(start(1) == Blocker::LowMemory && !busy() && status() == Status::Failed);
  ++cases;
}

void prewarming() {
  resetAll();
  prewarm();
  assert(mic::prepares == 1);
  cancelPrewarm();
  assert(mic::mainEnds == 1);
  cancelPrewarm();
  assert(mic::mainEnds == 1);
  voice::assistant().runningFlag = true;
  prewarm();
  assert(mic::prepares == 1);
  voice::assistant().runningFlag = false;
  prewarm();
  voice::assistant().runningFlag = true;  // a chat took the module over
  cancelPrewarm();
  assert(mic::mainEnds == 1);
  voice::assistant().runningFlag = false;
  prewarm();
  assert(start(3) == Blocker::None && waitFor(Status::Recording, 3000));
  cancelPrewarm();  // the recording owns the module now
  assert(mic::mainEnds == 1 && mic::active);
  stop();
  assert(waitIdle(5000) && mic::mainEnds == 1);
  mic::supported = false;
  const int prepares = mic::prepares;
  prewarm();
  assert(mic::prepares == prepares);
  ++cases;
}

void addsToCapsule() {
  // Recorded on a capsule's page: the capsule's id ends the saved name (only there: the .part
  // is the usual one), so the upload sends it as X-Capture-Ref even after a reboot.
  const char* ref = "0f8e7d6c-5b4a-4321-8fed-cba987654321";
  resetAll();
  assert(start(1700000000123LL, ref) == Blocker::None && waitFor(Status::Recording, 3000));
  assert(std::strcmp(fs::only()->path, "/.bobo/capsules/1700000000123-c0ffee42.part") == 0);
  mic::feedFrames(50);
  assert(mic::drained(3000));
  stop();
  assert(waitIdle(5000) && status() == Status::Saved);
  assert(std::strcmp(fs::only()->path,
                     "/.bobo/capsules/1700000000123-1000-c0ffee42@0f8e7d6c-5b4a-4321-8fed-cba987654321.bcap") == 0);
  assert(std::strcmp(savedName(), "1700000000123-1000-c0ffee42@0f8e7d6c-5b4a-4321-8fed-cba987654321") == 0);
  char parsed[kRefLen + 1];
  assert(refOfName(fs::only()->path, parsed) && std::strcmp(parsed, ref) == 0);
  verifyFile(*fs::only(), 50);
  ++cases;
  // Anything but a UUID, and the next recording without one: new capsules.
  for (const char* other : {"not-a-capsule", "0f8e7d6c-5b4a-4321-8fed-cba98765432", static_cast<const char*>(nullptr)}) {
    resetAll();
    assert(record(50, 1700000000123LL, other) == Status::Saved);
    assert(std::strcmp(fs::only()->path, "/.bobo/capsules/1700000000123-1000-c0ffee42.bcap") == 0);
    assert(!refOfName(fs::only()->path, parsed) && !parsed[0]);
    ++cases;
  }
}

int main() {
  mainThread = pthread_self();
  savesAndNames();
  addsToCapsule();
  minimumAndMaximum();
  blockers();
  uploadRunning();
  failures();
  prewarming();
  assert(queue::offMain == 0);
  std::printf("real CapsuleRecorder: %u scenarios; BCP1 header + u16-length Opus frames, .part -> <start>-<ms>-<id>.bcap, <1 s deleted, 60 s cap, stop idempotent, busy/waitIdle, allocation-free capture, upload queue only on the main task\n", cases);
}
"""

# --------------------------------------------------------------------------
# CapsuleRecordActivity with a scripted recorder.
# --------------------------------------------------------------------------

PAGE_STUBS = {
    # CapsuleRecordActivity.cpp names <Arduino.h> itself (its millis() no longer arrives through Activity.h);
    # the Activity.h stand-in below still defines millis().
    "Arduino.h": "#pragma once\n",
    # The file names <bobo/time.h>; bobo::time's clock is forwarded in that stand-in too.
    "bobo/time.h": "#pragma once\n",
    # Camera absent, not a save without a name: Saved must close without
    # launching a photo page or drawing any part of its prompt.
    "camera/Camera.h": r"""
#pragma once
namespace camera {
inline void probeIfUnknown() {}
inline bool present() { return false; }
}
""",
    "camera/CameraUi.h": r"""
#pragma once
#include <cstdlib>
#include <GfxRenderer.h>
namespace camera::ui {
inline void drawArc(const GfxRenderer&, int, int, int, int, float) { std::abort(); }
inline void drawGlyph(const GfxRenderer&, int, int, float, bool) { std::abort(); }
}
""",
    "CapsulePhotoActivity.h": r"""
#pragma once
#include "activities/Activity.h"
class CapsulePhotoActivity final : public Activity {
 public:
  CapsulePhotoActivity(GfxRenderer& r, MappedInputManager& m, std::string) : Activity("CapsulePhoto", r, m) {
    std::abort();
  }
};
""",
    "activities/Activity.h": r"""
#pragma once
#include <GfxRenderer.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <cstdlib>
#include <functional>
#include <memory>
#include "MappedInputManager.h"
struct ActivityResult {};
using ActivityResultHandler = std::function<void(const ActivityResult&)>;
struct RenderLock {};
inline uint32_t fakeNow = 0;
inline uint32_t millis() { return fakeNow; }
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
inline int requestUpdates = 0, finishes = 0;
inline uint32_t lastUpdateAt = 0, minUpdateGap = UINT32_MAX;
class Activity {
 protected:
  std::string name;
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;

 public:
  Activity(std::string n, GfxRenderer& r, MappedInputManager& m) : name(std::move(n)), renderer(r), mappedInput(m) {}
  virtual ~Activity() = default;
  virtual void onEnter() {}
  virtual void onExit() {}
  virtual void loop() {}
  virtual void render(RenderLock&&) {}
  virtual bool preventAutoSleep() { return false; }
  virtual bool handleHomeGesture() { return false; }
  virtual bool suppressesGlobalInput() const { return false; }
  const std::string& activityName() const { return name; }
  void requestUpdate(bool = false) {
    if (requestUpdates) minUpdateGap = std::min(minUpdateGap, fakeNow - lastUpdateAt);
    lastUpdateAt = fakeNow;
    ++requestUpdates;
  }
  void startActivityForResult(std::unique_ptr<Activity>&&, ActivityResultHandler) { std::abort(); }
  static void finish() { ++finishes; }
};
""",
    "MappedInputManager.h": r"""
#pragma once
struct MappedInputManager {
  enum class Button { Back, Confirm, Left, Right, Up, Down };  // all six: a tap-started recording stops on any key
  bool held = true, pressEdge = false;
  int swallows = 0;
  bool isPressed(Button b) const { return b == Button::Confirm && held; }
  bool wasPressed(Button b, bool = true) const { return b == Button::Confirm && pressEdge; }
  bool wasReleased(Button) const { return false; }
  bool wasScreenTapped(int&, int&) const { return false; }
  void swallowRelease(Button) { ++swallows; }
};
""",
    "HapticFeedback.h": r"""
#pragma once
namespace haptic_feedback {
inline int shortCalls = 0, longCalls = 0;
inline void touchAction(bool longPress = false) { ++(longPress ? longCalls : shortCalls); }
}
""",
    "components/UITheme.h": r"""
#pragma once
#include <GfxRenderer.h>
#include "components/themes/BaseTheme.h"
struct ThemeMetrics {
  int topPadding = 40;
};
struct UITheme {
  static UITheme& getInstance() {
    static UITheme theme;
    return theme;
  }
  const ThemeMetrics& getMetrics() const { return metrics; }
  ThemeMetrics metrics;
};
struct Gui {
  mutable int popups = 0;
  mutable const char* last = nullptr;
  Rect drawPopup(const GfxRenderer& r, const char* message) const {
    ++popups;
    last = message;
    r.displayBuffer();
    return Rect{};
  }
};
inline Gui GUI;
""",
    "components/UiChrome.h": r"""
#pragma once
#include <GfxRenderer.h>
#include "components/themes/BaseTheme.h"
namespace ui::chrome {
inline void fillCircle(auto&&...) {}
inline void strokeCircle(auto&&...) {}
inline void card(auto&&...) {}
struct Fill { Rect rect; bool black; };
inline void fillCircle(const GfxRenderer&, int, int, int, bool = true) { std::abort(); }
inline void strokeCircle(const GfxRenderer&, int, int, int, int, bool = true) { std::abort(); }
inline void card(const GfxRenderer&, const Rect&, bool, int) {}
inline Fill fills[256];
inline int fillCount = 0;
inline void fillCapsule(const GfxRenderer&, const Rect& rect, bool black = true) {
  if (fillCount < 256) fills[fillCount] = Fill{rect, black};
  ++fillCount;
}
}
""",
}

PAGE_I18N = r"""
#pragma once
enum StrId { STR_CAPSULE_TOO_SHORT, STR_CAPSULE_MIC_BUSY, STR_CAPSULE_LOW_MEMORY, STR_CAPSULE_QUEUE_FULL, STR_CAPSULE_FAILED,
             STR_CAM_PROMPT_TITLE, STR_CAM_PROMPT_HINT, STR_CAPSULE_APPENDED, STR_CAPSULE_APPEND_TO_FMT,
             STR_CAPSULE_THIS_ONE };
inline const char* tr(StrId id) {
  static const char* const names[] = {"TOO_SHORT", "MIC_BUSY", "LOW_MEMORY", "QUEUE_FULL", "FAILED", "PHOTO", "TAP",
                                      "APPENDED", "APPEND_TO:%s", "THIS_ONE"};
  return names[id];
}
"""

PAGE_CHECK = r"""
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include "CapsuleRecordActivity.h"
#include "HapticFeedback.h"
#include "ai/CapsuleRecorder.h"
#include "components/AiKeyAnchor.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"

using namespace voice::capsule;
namespace rec { Blocker startResult = Blocker::None; int starts = 0, stops = 0; int64_t startedAt = -1; Status status = Status::Idle; Blocker failure = Blocker::None; const char* ref = "-"; }
namespace voice::capsule {
bool supported() { return true; }
Blocker blocker() { return rec::startResult; }
void prewarm() {}
void cancelPrewarm() {}
Blocker start(int64_t t, const char* ref) {
  ++rec::starts;
  rec::startedAt = t;
  rec::ref = ref;
  if (rec::startResult == Blocker::None) rec::status = Status::Starting;
  return rec::startResult;
}
void stop() { ++rec::stops; }
bool busy() { return false; }
Status status() { return rec::status; }
const char* savedName() { assert(rec::status == Status::Saved); return "1700000000000-1000-c0ffee42"; }
Blocker failure() { return rec::failure; }
bool waitIdle(uint32_t) { return true; }
void service() {}
}

constexpr uint32_t kRefresh = ui::pick(1000u, 2000u);
unsigned cases = 0;

struct Page {
  GfxRenderer r;
  MappedInputManager in;
  CapsuleRecordActivity page;
  explicit Page(int o, Blocker startResult = Blocker::None, const char* capsule = nullptr, const char* title = nullptr)
      : r(o, ui::kLargeScreen), page(r, in, 1700000000000LL, false, capsule, title) {
    rec::startResult = startResult;
    rec::starts = rec::stops = 0;
    rec::status = Status::Idle;
    rec::failure = Blocker::None;
    requestUpdates = finishes = 0;
    lastUpdateAt = 0;
    minUpdateGap = UINT32_MAX;
    haptic_feedback::shortCalls = haptic_feedback::longCalls = 0;
    GUI.popups = 0;
    GUI.last = nullptr;
    fakeNow = 5000;
    page.onEnter();
  }
  void tick(uint32_t ms = 10) {
    fakeNow += ms;
    page.loop();
    in.pressEdge = false;
  }
  void draw() {
    ui::chrome::fillCount = 0;
    page.render(RenderLock{});
  }
};

void drawsAndGrows() {
  for (int o = 0; o < 4; ++o) {
    Page p(o);
    assert(rec::starts == 1 && rec::startedAt == 1700000000000LL && requestUpdates == 1);
    assert(p.page.suppressesGlobalInput() && p.page.preventAutoSleep() && p.page.activityName() == "CapsuleRecord");
    p.draw();
    const AiKeyAnchor anchor = aiKeyAnchor(p.r);
    const Rect bubble = aikey::bubbleRect(p.r, anchor, 0);
    assert(ui::chrome::fillCount >= 5 && p.r.displays == 1 && p.r.lastRefresh == HalDisplay::FAST_REFRESH);
    assert(!ui::chrome::fills[0].black && ui::chrome::fills[1].black);
    const Rect& drawn = ui::chrome::fills[1].rect;
    assert(drawn.x == bubble.x && drawn.y == bubble.y && drawn.width == bubble.width && drawn.height == bubble.height);
    for (int i = 2; i < ui::chrome::fillCount; ++i) assert(!ui::chrome::fills[i].black);
    for (int i = 0; i < 30; ++i) p.tick();
    assert(haptic_feedback::longCalls == 0);  // microphone not live yet
    rec::status = Status::Ready;
    p.tick();
    assert(haptic_feedback::longCalls == 1 && haptic_feedback::shortCalls == 0);
    // Held to the cap: one refresh per period at most, only when the length changes.
    rec::status = Status::Recording;
    int expected = 1;
    uint32_t shown = 0;
    while (fakeNow - 5000 + 10 < kMaxMs) {
      p.tick();
      const uint32_t step = (fakeNow - 5000) / kRefresh * kRefresh;
      if (aikey::bubbleLength(p.r, anchor, step) != aikey::bubbleLength(p.r, anchor, shown)) {
        shown = step;
        ++expected;
        assert(requestUpdates == expected);
        p.draw();
      }
    }
    assert(requestUpdates == expected && expected > 3 && minUpdateGap >= kRefresh && rec::stops == 0);
    assert(p.r.displays == expected && GUI.popups == 0);
    p.tick();  // the page's own cap
    assert(rec::stops == 1 && finishes == 0);
    rec::status = Status::Saved;
    p.tick();
    assert(finishes == 1 && haptic_feedback::shortCalls == 1 && haptic_feedback::longCalls == 1);
    ++cases;
  }
}

void releasedBeforeReady() {
  Page p(0);
  for (int i = 0; i < 30; ++i) p.tick();  // the module is still waking
  p.in.held = false;
  p.tick();
  assert(rec::stops == 1);
  rec::status = Status::Ready;  // the task may still get there
  p.tick();
  rec::status = Status::TooShort;
  p.tick();
  p.draw();
  assert(GUI.popups == 1 && std::strcmp(GUI.last, "TOO_SHORT") == 0);
  for (int i = 0; i < 200; ++i) p.tick();
  assert(finishes == 1 && haptic_feedback::longCalls == 0 && haptic_feedback::shortCalls == 0);
  ++cases;
}

void releaseSaves() {
  Page p(0);
  rec::status = Status::Recording;
  p.tick();
  p.in.held = false;
  p.tick();
  assert(rec::stops == 1 && finishes == 0);
  rec::status = Status::Saving;
  for (int i = 0; i < 50; ++i) p.tick();
  assert(finishes == 0 && haptic_feedback::shortCalls == 0);
  rec::status = Status::Saved;
  p.tick();
  assert(finishes == 1 && haptic_feedback::shortCalls == 1 && haptic_feedback::longCalls == 1 && GUI.popups == 0);
  const int displays = p.r.displays;
  p.draw();
  for (int i = 0; i < 300; ++i) p.tick();
  assert(finishes == 1 && haptic_feedback::shortCalls == 1 && p.r.displays == displays);
  ++cases;
}

void appendSaves() {
  // Started on a capsule's page: the recorder gets the capsule, and the saved recording is
  // confirmed in one popup (no photo prompt); the page closes once it has shown and the key is up.
  const char* capsule = "0f8e7d6c-5b4a-4321-8fed-cba987654321";
  Page p(0, Blocker::None, capsule, "设计一个抛硬币的应用");
  assert(rec::starts == 1 && rec::ref && std::strcmp(rec::ref, capsule) == 0);
  rec::status = Status::Recording;
  p.tick();
  // While it records, the page says where the words go: 追加到：<the capsule's title>.
  p.draw();
  assert(p.r.texts == 1 && p.r.lastText == "APPEND_TO:设计一个抛硬币的应用");
  p.in.held = false;
  p.tick();
  rec::status = Status::Saved;
  p.tick();
  p.draw();
  assert(GUI.popups == 1 && std::strcmp(GUI.last, "APPENDED") == 0 && haptic_feedback::shortCalls == 1);
  for (int i = 0; i < 140; ++i) p.tick();
  assert(finishes == 0);
  for (int i = 0; i < 20; ++i) p.tick();
  assert(finishes == 1 && GUI.popups == 1);
  ++cases;
  // Anything but a UUID is a new capsule, and says nothing of an addition.
  Page plain(0, Blocker::None, "not-a-capsule", "标题");
  assert(rec::starts == 1 && rec::ref == nullptr);
  rec::status = Status::Recording;
  plain.tick();
  plain.draw();
  assert(plain.r.texts == 0);
  ++cases;
  // A capsule without a title on its page: 追加到：这条胶囊.
  Page untitled(0, Blocker::None, capsule);
  rec::status = Status::Recording;
  untitled.tick();
  untitled.draw();
  assert(untitled.r.lastText == "APPEND_TO:THIS_ONE");
  ++cases;
}

void noticeOnce(Status final, Blocker why, const char* text) {
  Page p(1);
  rec::status = Status::Recording;
  p.in.held = false;
  p.tick();
  rec::status = final;
  rec::failure = why;
  const int updates = requestUpdates;
  p.tick();
  assert(requestUpdates == updates + 1);
  p.draw();
  assert(GUI.popups == 1 && std::strcmp(GUI.last, text) == 0 && ui::chrome::fillCount == 0);
  p.in.pressEdge = true;  // pressed again meanwhile: its release stays away from the page below
  p.in.held = true;
  p.tick();
  assert(p.in.swallows == 1);
  p.in.held = false;
  for (int i = 0; i < 148; ++i) p.tick();
  assert(finishes == 0);
  for (int i = 0; i < 3; ++i) p.tick();
  assert(finishes == 1 && haptic_feedback::shortCalls == 0 && requestUpdates == updates + 1);
  assert(haptic_feedback::longCalls == 0);  // let go in the frame Recording was first seen
  ++cases;
}

void blockedStart() {
  for (const auto& [why, text] : {std::pair{Blocker::QueueFull, "QUEUE_FULL"}, std::pair{Blocker::MicBusy, "MIC_BUSY"},
                                  std::pair{Blocker::LowMemory, "LOW_MEMORY"}, std::pair{Blocker::NoStorage, "FAILED"}}) {
    Page p(2, why);
    p.draw();
    assert(GUI.popups == 1 && std::strcmp(GUI.last, text) == 0);
    for (int i = 0; i < 300; ++i) p.tick();  // still held
    assert(finishes == 0);
    p.in.held = false;
    p.tick();
    assert(finishes == 1 && rec::stops == 0 && haptic_feedback::longCalls == 0);
    ++cases;
  }
}

void exits() {
  {
    Page p(3);
    rec::status = Status::Recording;
    assert(p.page.handleHomeGesture() && rec::stops == 1 && finishes == 1);
    p.tick();
    assert(finishes == 1);
    p.page.onExit();
    assert(rec::stops == 2);
    ++cases;
  }
  {
    // A recorder that ends itself (60 s) closes the page while the key is still down.
    Page p(0);
    rec::status = Status::Saving;
    p.tick();
    assert(rec::stops == 1);
    rec::status = Status::Saved;
    p.tick();
    assert(finishes == 1 && haptic_feedback::shortCalls == 1);
    ++cases;
  }
  {
    // A save that hangs: the page leaves after 3 s, quietly.
    Page p(0);
    rec::status = Status::Recording;
    p.in.held = false;
    p.tick();
    rec::status = Status::Saving;
    for (int i = 0; i < 299; ++i) p.tick();
    assert(finishes == 0);
    p.tick();
    assert(finishes == 1 && haptic_feedback::shortCalls == 0 && GUI.popups == 0);
    ++cases;
  }
}

int main() {
  drawsAndGrows();
  releasedBeforeReady();
  releaseSaves();
  appendSaves();
  noticeOnce(Status::TooShort, Blocker::None, "TOO_SHORT");
  noticeOnce(Status::Failed, Blocker::LowMemory, "LOW_MEMORY");
  noticeOnce(Status::Failed, Blocker::Failed, "FAILED");
  blockedStart();
  exits();
  std::printf("%s real CapsuleRecordActivity: %u scenarios; one long buzz once the mic is live, bubble refresh every %u ms only on growth, release saves with one short buzz, one popup on failure\n",
              ui::kLargeScreen ? "S31" : "S3", cases, static_cast<unsigned>(kRefresh));
}
"""


def renderer_methods():
    source = read("lib/GfxRenderer/GfxRenderer.cpp")
    # inline: the page harness includes them from two translation units.
    return "".join("inline " + method(source, signature) for signature in (
        "int GfxRenderer::getScreenWidth() const", "int GfxRenderer::getScreenHeight() const",
        "void GfxRenderer::tapToLogical(", "void GfxRenderer::getOrientedViewableTRBL("))


def queue_header():
    path = SRC / "ai/CapsuleQueue.h"
    return path.read_text(encoding="utf-8") if path.exists() else QUEUE_STUB


def key_files():
    manager = read("src/activities/ActivityManager.cpp")
    # Compile the production feature probe twice, with isolated include paths and the
    # stand-in PetEntry.h present both times: BOBO_PET_HOME alone picks the mode.
    probe = re.search(r'#if __has_include\("pet/PetEntry.h"\).*?#endif\n', manager, re.S)[0]
    loop = probe + method(read("src/MappedInputManager.cpp"), "int MappedInputManager::getPressedFrontButton()")
    loop += method(manager, "bool physicalAiKeyDown(")
    loop += "".join(method(manager, signature) for signature in (
        "void ActivityManager::loop()", "void ActivityManager::preemptVoiceKey(", "bool ActivityManager::handleVoiceKey()",
        "void ActivityManager::voiceKeyShortPress()"))
    stubs = KEY_STUBS.replace('#include "ai/CapsuleRecorder.h"\n',
                              '#include "ai/CapsuleRecorder.h"\n#include "CapsuleQueue.h"\n')
    return {"key/Stubs.h": stubs, "key/CapsuleQueue.h": queue_header(), "key/SdPaths.h": read("lib/hal/SdPaths.h"),
            "key/KeyLoop.inc": loop,
            "key/activities/MainTab.h": read("src/activities/MainTab.h"),
            "key/components/UiDensity.h": read("src/components/UiDensity.h"),
            "key/ai/CapsuleRecorder.h": read("src/ai/CapsuleRecorder.h"),
            "with-pet/pet/PetEntry.h": PET_ENTRY,
            "key/check.cpp": KEY_CHECK, "key/components/themes/BaseTheme.h": RECT}


def anchor_files():
    return {"anchor/GfxRenderer.h": RENDERER, "anchor/BoardGeometry.h": layout.board_geometry(),
            "anchor/RendererMethods.inc": renderer_methods(), "anchor/components/themes/BaseTheme.h": RECT,
            "anchor/check.cpp": ANCHOR_CHECK}


def recorder_files():
    files = {f"rec/sys/{name}": text for name, text in REC_SYS.items()}
    files.update({f"rec/{name}": text for name, text in REC_LOCAL.items()})
    files["rec/PlaybackFocus.h"] = read("src/ai/PlaybackFocus.h")
    files["rec/CapsuleQueue.h"] = queue_header()
    files["rec/SdPaths.h"] = read("lib/hal/SdPaths.h")
    files["rec/CapsuleRecorder.cpp"] = read("src/ai/CapsuleRecorder.cpp")
    files["rec/CapsuleRecorder.h"] = read("src/ai/CapsuleRecorder.h")
    files["rec/check.cpp"] = REC_CHECK
    return files


def page_files():
    files = {f"page/{name}": text for name, text in PAGE_STUBS.items()}
    files.update({
        "page/sys/GfxRenderer.h": RENDERER, "page/sys/BoardGeometry.h": layout.board_geometry(),
        "page/sys/RendererMethods.inc": renderer_methods(), "page/sys/I18n.h": PAGE_I18N,
        "page/sys/Memory.h": read("lib/Memory/Memory.h"), "page/fontIds.h": read("src/fontIds.h"),
        "page/components/themes/BaseTheme.h": RECT,
        "page/components/UiDensity.h": read("src/components/UiDensity.h"),
        "page/components/AiKeyAnchor.h": read("src/components/AiKeyAnchor.h"),
        "page/ai/CapsuleRecorder.h": read("src/ai/CapsuleRecorder.h"),
        "page/CapsuleRecordActivity.h": read("src/activities/ai/CapsuleRecordActivity.h"),
        "page/CapsuleRecordActivity.cpp": read("src/activities/ai/CapsuleRecordActivity.cpp"),
        "page/check.cpp": PAGE_CHECK,
    })
    return files


class CapsuleVoiceKeyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which(os.environ.get("CXX", "g++")) or shutil.which("clang++")
        cls.prefix = []
        if compiler:
            target_path = str
        elif os.name == "nt" and shutil.which("wsl"):
            cls.prefix = ["wsl", "-d", "Ubuntu", "--exec"]
            compiler = "g++"

            def target_path(path):
                return subprocess.check_output(cls.prefix + ["wslpath", "-u", str(path)], text=True).strip()
        else:
            raise unittest.SkipTest("C++20 compiler unavailable; native G++/Clang or existing WSL Ubuntu required")
        temporary = tempfile.TemporaryDirectory(prefix=".capsule-voice-", dir=ROOT / "test")
        cls.addClassCleanup(temporary.cleanup)
        directory = Path(temporary.name)
        for name, text in {**key_files(), **anchor_files(), **recorder_files(), **page_files()}.items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        flags = ["-std=c++20", "-Wall", "-Wextra", "-Werror", "-pedantic", "-fno-exceptions", "-fno-rtti", "-O2"]
        exe = ".exe" if os.name == "nt" and not cls.prefix else ""

        def build(name, large, includes, sources, extra=()):
            output = directory / f"{name}-{large}{exe}"
            command = cls.prefix + [compiler, *flags, f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}", *extra]
            for include in includes:
                command += ["-I", target_path(include)]
            command += [target_path(source) for source in sources] + ["-o", target_path(output)]
            result = subprocess.run(command, text=True, capture_output=True, timeout=180, cwd=ROOT)
            if result.returncode:
                raise AssertionError(" ".join(map(str, command)) + "\n" + result.stdout + result.stderr)
            return target_path(output)

        cls.binaries = {}
        for large in (0, 1):
            for name, pet_home in [("key", 0), ("pet-key", 1)]:
                cls.binaries[(name, large)] = build(name, large, [directory / "key", directory / "with-pet"],
                    [directory / "key/check.cpp"], [f"-DFREEINK_DEVICE_METALIO_EINK4={1 - large}",
                                                    f"-DEXPECT_PET={pet_home}", f"-DBOBO_PET_HOME={pet_home}"])
            cls.binaries[("anchor", large)] = build("anchor", large, [directory / "anchor", SRC],
                                                    [directory / "anchor/check.cpp"])
            cls.binaries[("page", large)] = build("page", large, [directory / "page/sys", directory / "page"],
                                                  [directory / "page/check.cpp",
                                                   directory / "page/CapsuleRecordActivity.cpp"])
        cls.binaries[("rec", 0)] = build("rec", 0, [directory / "rec/sys", directory / "rec",
                                                     ROOT / "lib/bobo-hal/include", ROOT / "lib/bobo-hal/host"],
                                         [directory / "rec/check.cpp", directory / "rec/CapsuleRecorder.cpp"],
                                         ["-pthread"])

    def run_binary(self, name, densities=(0, 1)):
        for large in densities:
            with self.subTest(density="S31" if large else "S3"):
                result = subprocess.run(self.prefix + [self.binaries[(name, large)]], text=True,
                                        capture_output=True, timeout=120, cwd=ROOT)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                print(result.stdout, end="", flush=True)

    def test_ai_key_state_machine_in_real_loop(self):
        self.run_binary("key")

    def test_pet_key_state_machine_in_real_loop(self):
        self.run_binary("pet-key")

    def test_anchor_and_bubble_geometry(self):
        self.run_binary("anchor")

    def test_recorder_file_format_and_lifecycle(self):
        self.run_binary("rec", densities=(0,))

    def test_record_page(self):
        self.run_binary("page")

    def test_assistant_refuses_while_recording(self):
        body = method(read("src/ai/VoiceAssistant.cpp"), "bool VoiceAssistant::start(Route route)")
        first = body.split("{", 1)[1].strip().splitlines()
        statements = [line.strip() for line in first if line.strip() and not line.strip().startswith("//")]
        # A disabled route may already have returned (r6). Busy must still short-circuit before even
        # acquiring playback focus (S4); neither rejected path may cancel an upload or allocate the chat task.
        busy = statements.index("if (capsule::busy() || !playbackFocus::acquire()) return false;")
        # The chat goes first: it cancels a capsule upload (start() runs on the main task).
        self.assertEqual(statements[busy + 1], "capsule::cancelUpload();")


if __name__ == "__main__":
    unittest.main()
