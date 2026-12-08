"""Offline UI integration regressions: python -B test/test_apps_orb_integration.py -v.

Compile the complete, verbatim ActivityManager::loop() from production together
with the real MainTabBarHelper for both densities, without the optional S8 pet. Only its environment is fake:
input, activity lifecycle, render locks and the haptic sink (counts calls BEFORE
any HAL rate limit can hide a duplicate). No copy of the routing algorithm.
Also compile the real TodayHomeUi::layout() and TasksActivity::render() (Braun v2).
Their drawing helpers and fonts are doubles; these tests check the content reservations
(test/today_ui renders both pages pixel by pixel on both boards).
The separate haptic agent's tests own HAL/input replay coverage and stay untouched.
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


INPUT = r"""
#pragma once
#include <utility>
struct HalGPIO { static constexpr int BTN_CONFIRM = 1; };
namespace bobo::input { inline constexpr int BTN_CONFIRM = HalGPIO::BTN_CONFIRM; }  // after the bobo-hal input migration
struct MappedInputManager {
  enum class Button { Back, Confirm };
  bool touch = true, tapped = false, logicalOk = false;
  bool bootHeld = false, bootDown = false, bootUp = false, suppressBootUp = false;
  static inline bool injectedDown = false, injectedUp = false;
  int x = 0, y = 0, reads = 0, swallowed = 0, consumedUps = 0;
  static inline int injected = 0, replayEnds = 0, injectedX = 0, injectedY = 0;
  void tap(int tx, int ty) { x = tx; y = ty; tapped = true; }
  void bootFrame(bool held) {
    bootDown = held && !bootHeld;
    bootUp = !held && bootHeld;
    bootHeld = held;
  }
  int getPressedFrontButton() const { return bootDown ? HalGPIO::BTN_CONFIRM : -1; }
  bool replaying() const { return false; }
  bool consumeSuppressedRelease() {
    if (!bootUp || !std::exchange(suppressBootUp, false)) return false;
    ++consumedUps;
    return true;
  }
  // S3 (appcore): ActivityManager::loop sets the light-app back band first; no input effect.
  void setBackEdgeFraction(float) const {}
  bool wasLongPressed(Button, int) { return false; }
  bool wasHeaderBackLongPress() { return false; }
  bool wasHomeGesture() { return false; }
  bool hasTouch() const { return touch; }
  bool wasScreenTapped(int& tx, int& ty) {
    ++reads;
    if (!std::exchange(tapped, false)) return false;
    tx = x; ty = y; return true;
  }
  bool wasTopEdgeDownSwipe() { return false; }
  bool wasPressed(Button b) { return b == Button::Confirm && (std::exchange(injectedDown, false) || logicalOk || bootDown); }
  bool wasReleased(Button b) { return b == Button::Confirm && (std::exchange(injectedUp, false) || logicalOk || bootUp); }
  bool isPressed(Button b) const { return b == Button::Confirm && bootHeld; }
  void swallowRelease(Button b) { if (isPressed(b)) { suppressBootUp = true; ++swallowed; } }
  static void injectTap(int tx, int ty) { ++injected; injectedX = tx; injectedY = ty; }
  static void injectButtonPress(Button b, bool = true) { injectedDown = b == Button::Confirm; }
  static void injectButtonRelease(Button b) { injectedUp = b == Button::Confirm; }
  static void endReplay() { injectedDown = injectedUp = false; ++replayEnds; }
};
"""

MANAGER = r"""
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <GfxRenderer.h>
#include <MappedInputManager.h>
#include "activities/MainTab.h"
#include "ai/CapsuleRecorder.h"
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
#define LOG_ERR(...) ((void)0)
inline unsigned fakeClock = 1234;
inline unsigned millis() { return fakeClock; }
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
inline constexpr int eIncrement = 0;
inline void xTaskNotify(void*, int, int) {}
namespace bobo::os { inline void notify_increment(void*) {} }  // the same wake-up after the bobo-hal migration
namespace BoardConfig {
inline bool isMetalioEInk4() { return !ui::kLargeScreen; }
inline bool isMetalioEInk4Plus() { return ui::kLargeScreen; }
}
struct Settings { int aiVoiceRoute = 0, frontButtonConfirm = HalGPIO::BTN_CONFIRM; };
inline Settings SETTINGS;
namespace WeReadSession { inline bool active() { return false; } }
namespace HeaderBackTapTarget { inline bool contains(int, int) { return false; } inline void clear() {} }
namespace HeaderActionTapTarget { inline bool contains(int, int) { return false; } inline void clear() {} }
namespace haptic_feedback { inline int calls = 0; inline void touchAction(bool = false) { ++calls; } }
namespace trustedtime { inline int64_t trustedNow() { return 0; } }
// The AI key's capsule recorder (test_capsule_voice_key.py covers it); a hold never happens here.
namespace voice {
struct VoiceAssistant { bool running() const { return false; } };
inline VoiceAssistant& assistant() { static VoiceAssistant a; return a; }
namespace capsule {
bool supported() { return true; }
Blocker blocker() { return Blocker::None; }
void prewarm() {}
void cancelPrewarm() {}
void service() {}
void cancelUpload() {}
}
}
template <typename T, typename... Args>
std::unique_ptr<T> makeUniqueNoThrow(Args&&... args) { return std::make_unique<T>(std::forward<Args>(args)...); }
struct RenderLock {
  enum class Mode { Try };
  static inline bool available = true;
  explicit RenderLock(Mode) {}
  bool ownsLock() const { return available; }
  void unlock() {}
};
struct ActivityResult {};
struct Activity {
  MainTab tab;
  std::string name = "TestMainPage";
  bool reader = false, buffered = false;
  MappedInputManager* input = nullptr;
  int loops = 0, okDowns = 0, okUps = 0;
  ActivityResult result;
  std::function<void(ActivityResult)> resultHandler;
  explicit Activity(MainTab t = MainTab::None) : tab(t) {}
  virtual ~Activity() = default;
  bool requiresExclusiveStorageLoop() const { return false; }
  float backEdgeFraction() const { return -1.0f; }  // S3 (appcore): SDK default band
  bool isHomeActivity() const { return tab == MainTab::Recent; }
  bool handleHomeGesture() { return false; }
  bool buffersInputDuringRender() const { return buffered; }
  bool isWeReadApp() const { return false; }
  bool suppressesGlobalInput() const { return false; }
  bool ownsConfirmHold() const { return false; }
  MainTab mainTab() const { return tab; }
  void loop() {
    ++loops;
    if (input && input->wasPressed(MappedInputManager::Button::Confirm)) ++okDowns;
    if (input && input->wasReleased(MappedInputManager::Button::Confirm)) ++okUps;
  }
  void onEnter() {}
  void onExit() {}
};
struct FrontlightPanelActivity : Activity {
  FrontlightPanelActivity(GfxRenderer&, MappedInputManager&) { name = "FrontlightPanel"; }
};
struct AiAssistantActivity : Activity {
  enum class Entry : uint8_t { Default, Pet, Key };
  AiAssistantActivity(GfxRenderer&, MappedInputManager&, Entry = Entry::Default) { name = "AiAssistant"; }
  void onVoiceKey() {}
};
struct AiSettingsActivity : Activity {
  AiSettingsActivity(GfxRenderer&, MappedInputManager&) { name = "AiSettings"; }
};
struct CapsuleRecordActivity : Activity {
  CapsuleRecordActivity(GfxRenderer&, MappedInputManager&, int64_t) { name = "CapsuleRecord"; }
};
// S4 (services): the loop dispatches a queued granted-reader request; these scenarios have none
// (same idle double as test_capsule_voice_key.py).
namespace bobo::svc {
struct IdleReader { bool queued() const { return false; } void dispatchResume() {} };
inline IdleReader& systemReader() { static IdleReader reader; return reader; }
}
struct ActivityManager {
  enum class PendingAction { None, Push, Pop, Replace };
  bool launchGrantedReader(bool) { std::abort(); }
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  std::unique_ptr<Activity> currentActivity, pendingActivity, followUpActivity_;
  std::vector<std::unique_ptr<Activity>> stackActivities;
  std::atomic<MainTab> pendingMainTab_{MainTab::None};
  PendingAction pendingAction = PendingAction::None;
  MainTab weReadOrigin_ = MainTab::None, last = MainTab::None;
  unsigned mainTabQueuedAt_ = 0;
  std::atomic<bool> requestedUpdate{false};
  void* renderTaskHandle = nullptr;
  int inputHead_ = 0, inputCount_ = 0, calls = 0, bufferedCalls = 0, pushes = 0;
  ActivityManager(GfxRenderer& r, MappedInputManager& m) : renderer(r), mappedInput(m) {}
  bool isReaderActivity() const { return currentActivity && currentActivity->reader; }
  void goToMainTab(MainTab target) { ++calls; last = target; currentActivity->tab = target; }
  void goHome() { goToMainTab(MainTab::Recent); }
  void pushActivity(std::unique_ptr<Activity> activity) {
    ++pushes; pendingActivity = std::move(activity); pendingAction = PendingAction::Push;
  }
  void exitActivity(const RenderLock&) { currentActivity.reset(); }
  void requestUpdate() { requestedUpdate.store(true); }
  void syncWeReadSession() {}
  // Actual replay implementation is tested by test/haptics, never duplicated here.
  void dispatchBufferedInput() { ++bufferedCalls; currentActivity->loop(); }
  void loop();
  enum class VoiceKey : uint8_t { Idle, Armed, Holding };
  VoiceKey voiceKey_ = VoiceKey::Idle;
  uint32_t voiceKeyAt_ = 0;
  bool voiceKeyPetTap_ = false, voiceKeyInjected_ = false, voiceKeyPrewarmed_ = false, voiceKeyHandoff_ = false;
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
inline GfxRenderer unusedRenderer(0);
inline MappedInputManager unusedInput;
inline ActivityManager activityManager(unusedRenderer, unusedInput);
"""

CONTENT = r"""
#include <algorithm>
#include <vector>
namespace chrome = ui::chrome;
inline constexpr int UI_10_FONT_ID = 10, UI_12_FONT_ID = 12, SMALL_FONT_ID = 8;
enum TextId { STR_TAB_TASKS };
inline const char* tr(TextId) { return "Tasks"; }
struct Gui { template<class... Args> void drawHeader(Args&&...) {} };
inline Gui GUI;
struct HalDisplay { enum RefreshMode { FAST_REFRESH }; };
namespace ui::chrome { inline constexpr int kSmallRadius = pick(8, 10); }
// What the real TodayHomeUi::layout() sizes its fixed lower half from: the time grid
// (components/TimeGridUi) and the agenda rows (components/PlannerUi).
namespace timegrid { inline int height(const GfxRenderer& r) { return ui::pick(68, 96) + r.getLineHeight(SMALL_FONT_ID); } }
namespace plannerui {
inline int agendaRowHeight(const GfxRenderer& r) {
  return std::max(ui::px(48), r.getLineHeight(UI_10_FONT_ID) + r.getLineHeight(SMALL_FONT_ID) + ui::pick(12, 16));
}
}
struct TodayHomeUi {
  GfxRenderer& renderer;
  int side_ = 0, right_ = 0, dateTop_ = 0, dateRule_ = 0, lowerRule_ = 0, footerRule_ = 0;
  Rect slotRect_{};
  explicit TodayHomeUi(GfxRenderer& r) : renderer(r) {}
  void layout();
};
struct OptionPopup { bool processRender(GfxRenderer&, const MappedInputManager&) const { return false; } };
struct TasksActivity {
  enum class Layer { Now, Day, Month };
  struct Target { Rect rect; };
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  Layer layer_ = Layer::Now, drawn = Layer::Now;
  std::vector<Target> targets_;
  std::vector<int> stops_;
  std::vector<const void*> drawnRows_;
  int cursor_ = 0, top = -1, bottom = -1;
  OptionPopup popup_;
  TasksActivity(GfxRenderer& r, MappedInputManager& m) : renderer(r), mappedInput(m) {}
  void drawSegments() {}
  void drawNowLayer(int t, int b) { drawn = Layer::Now; top = t; bottom = b; }
  void drawDayLayer(int t, int b) { drawn = Layer::Day; top = t; bottom = b; }
  void drawMonthLayer(int t, int b) { drawn = Layer::Month; top = t; bottom = b; }
  void render(RenderLock&&);
};
#include "ContentMethods.inc"
"""

HARNESS = r"""
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include "components/MainTabBarHelper.h"
#include "ActivityLoop.inc"
#include "ContentHarness.h"

static unsigned allocations = 0;
void* operator new(std::size_t n) { ++allocations; if (void* p = std::malloc(n)) return p; std::abort(); }
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
using namespace MainTabBarHelper;

struct Scenario {
  GfxRenderer r;
  MappedInputManager input;
  ActivityManager manager;
  Scenario(int orientation, MainTab tab, bool buffered = false) : r(orientation), manager(r, input) {
    manager.currentActivity = std::make_unique<Activity>(tab);
    manager.currentActivity->buffered = buffered;
    manager.currentActivity->input = &input;
    MappedInputManager::injectedDown = MappedInputManager::injectedUp = false;
    MappedInputManager::injected = MappedInputManager::replayEnds = 0;
    haptic_feedback::calls = 0;
    RenderLock::available = true;
    SETTINGS.aiVoiceRoute = 0;
  }
  void tap(int x, int y) { input.tap(x, y); manager.loop(); }
  void expect(int switches, int feedback, int passed = 0, int pageLoops = 0) const {
    assert(manager.calls == switches);
    assert(haptic_feedback::calls == feedback);
    assert(MappedInputManager::injected == passed);
    assert(manager.currentActivity->loops == pageLoops);
    assert(manager.bufferedCalls == (manager.currentActivity->buffered ? pageLoops : 0));
    assert(MappedInputManager::replayEnds == 0);
    assert(manager.pushes == 0);
  }
};

void routing() {
  unsigned scenarios = 0;
  for (int o = 0; o < 4; ++o) {
    GfxRenderer r(o);
    const auto orb = getAppsOrbRect(r);
    const int cx = orb.x + orb.width/2, barY = getTabBarRect(r).y;
    for (const auto current : MainTabs::values) for (bool buffered : {false, true}) {
      for (int y : {orb.y, orb.y - ORB_HALO}) {
        Scenario s(o, current, buffered);
        const unsigned before = allocations;
        s.tap(cx, y);
        s.expect(current != MainTab::Apps, current != MainTab::Apps);
        assert(s.manager.pendingMainTab_.load() == MainTab::None);
        assert(!s.input.tapped);
        assert(allocations == before);
        ++scenarios;
      }
      for (int i = 0; i < static_cast<int>(MainTabs::values.size()); ++i) {
        Scenario s(o, current, buffered);
        const auto bounds = MainTabs::tabBounds(i, r.getScreenWidth());
        const auto target = MainTabs::values[i];
        s.tap((bounds.left + bounds.right)/2, barY + 8);
        s.expect(target != current, target != current);
        ++scenarios;
      }
      {
        Scenario s(o, current, buffered);
        s.tap(cx, orb.y - ORB_HALO - ORB_ACTIVE_GAP);
        if (current == MainTab::Apps) s.expect(0, 0);
        else s.expect(0, 0, 1, 1);
        ++scenarios;
      }
      {
        Scenario s(o, current, buffered);
        s.tap(MainTabs::orbSlotWidth, barY);
        s.expect(0, 0); // Bar gap: consumed silently, never sent to page actions.
        ++scenarios;
      }
      for (const auto point : {std::pair{orb.x - ORB_HALO, orb.y - ORB_HALO},
                               std::pair{cx, orb.y - ORB_CONTENT_RISE - 1},
                               std::pair{-1, barY}, std::pair{r.getScreenWidth(), barY},
                               std::pair{cx, r.getScreenHeight()},
                               std::pair{std::numeric_limits<int>::min(), barY},
                               std::pair{std::numeric_limits<int>::max(), barY}}) {
        Scenario s(o, current, buffered);
        s.tap(point.first, point.second);
        s.expect(0, 0, 1, 1);
        assert(MappedInputManager::injectedX == point.first && MappedInputManager::injectedY == point.second);
        ++scenarios;
      }
    }
    for (int y : {orb.y, barY}) {
      Scenario s(o, MainTab::None);
      s.tap(cx, y); s.expect(0, 0, 1, 1); ++scenarios;
    }
    for (bool reader : {false, true}) {
      Scenario s(o, MainTab::Tasks);
      s.manager.currentActivity->reader = reader;
      s.input.touch = reader; // Reader OR no-touch: global navigation must not intercept.
      s.tap(cx, orb.y); s.expect(0, 0, 0, 1);
      assert(s.input.reads == 0 && s.input.tapped); ++scenarios;
    }
    {
      Scenario s(o, MainTab::Recent);
      s.tap(r.getScreenWidth()/2, 20);
      assert(haptic_feedback::calls == 1 && s.manager.pushes == 1);
      assert(s.manager.pendingActivity->name == "FrontlightPanel");
      assert(s.manager.calls == 0 && MappedInputManager::injected == 0);
      ++scenarios;
    }
    {
      Scenario s(o, MainTab::Recent);
      SETTINGS.aiVoiceRoute = 1;
      // A one-frame Home/Power OK is page input, even with an active voice route.
      s.input.logicalOk = true;
      s.manager.loop();
      s.input.logicalOk = false;
      s.manager.loop();
      s.expect(0, 0, 0, 2);
      assert(s.manager.currentActivity->okDowns == 1 && s.manager.currentActivity->okUps == 1);
      assert(s.input.swallowed == 0 && s.manager.voiceKey_ == ActivityManager::VoiceKey::Idle);
      ++scenarios;
    }
    for (int route : {0, 1}) {
      Scenario s(o, MainTab::Recent);
      SETTINGS.aiVoiceRoute = route;
      Activity* page = s.manager.currentActivity.get();
      s.input.bootFrame(true); s.manager.loop();
      assert(s.manager.voiceKey_ == ActivityManager::VoiceKey::Armed && page->loops == 0 && s.manager.pushes == 0);
      fakeClock += 40;
      s.input.bootFrame(false); s.manager.loop();
      assert(s.input.swallowed == 1 && s.input.consumedUps == 1 && haptic_feedback::calls == 0);
      // 2.6 (BOBO_PET_HOME 0): a tab's tap is the chat, or the AI settings with no service.
      assert(s.manager.pushes == 1 && s.manager.pendingActivity &&
             s.manager.pendingActivity->name == (route ? "AiAssistant" : "AiSettings"));
      assert(page->okDowns == 0 && page->okUps == 0);
      s.input.bootFrame(false); s.manager.loop();
      assert(s.manager.voiceKey_ == ActivityManager::VoiceKey::Idle && s.manager.pushes == 1);
      assert(page->okDowns == 0 && page->okUps == 0);
      ++scenarios;
    }
  }
  std::printf("%s real ActivityManager::loop: %u routing cases, 4 orientations, all main tabs, buffered/unbuffered; cap/halo/ring/reselect/gap/passthrough; accepted routes allocate nothing\n",
              ui::kLargeScreen ? "S31" : "S3", scenarios);
}

void queued() {
  for (int o = 0; o < 4; ++o) {
    GfxRenderer r(o);
    const auto orb = getAppsOrbRect(r);
    const int cx = orb.x + orb.width/2, barY = getTabBarRect(r).y;
    {
      Scenario s(o, MainTab::Tasks, true);
      RenderLock::available = false;
      s.manager.inputHead_ = 5; s.manager.inputCount_ = 7;
      s.tap(cx, orb.y); s.expect(0, 1);
      assert(s.manager.pendingMainTab_.load() == MainTab::Apps);
      assert(s.manager.mainTabQueuedAt_ == millis());
      s.tap(cx, orb.y); s.expect(0, 1); // Same queued target is not accepted twice.
      s.tap(MainTabs::orbSlotWidth, barY); s.expect(0, 1); // Gap does not cancel it.
      assert(s.manager.pendingMainTab_.load() == MainTab::Apps);
      s.manager.loop(); s.expect(0, 1);
      RenderLock::available = true;
      s.manager.loop(); s.expect(1, 1);
      assert(s.manager.last == MainTab::Apps && s.manager.pendingMainTab_.load() == MainTab::None);
      assert(s.manager.inputHead_ == 5 && s.manager.inputCount_ == 7);
    }
    {
      Scenario s(o, MainTab::Recent);
      RenderLock::available = false;
      s.tap(cx, orb.y); s.expect(0, 1);
      const auto recent = MainTabs::tabBounds(1, r.getScreenWidth());
      s.tap((recent.left + recent.right)/2, barY); s.expect(0, 1);
      assert(s.manager.pendingMainTab_.load() == MainTab::None); // Existing cancellation semantics.
      RenderLock::available = true;
      s.manager.loop(); s.expect(0, 1, 0, 1);
    }
    {
      Scenario s(o, MainTab::Recent);
      RenderLock::available = false;
      s.tap(cx, orb.y);
      const auto tasks = MainTabs::tabBounds(2, r.getScreenWidth());
      s.tap((tasks.left + tasks.right)/2, barY); s.expect(0, 2);
      assert(s.manager.pendingMainTab_.load() == MainTab::Tasks);
      RenderLock::available = true;
      s.manager.loop(); s.expect(1, 2);
      assert(s.manager.last == MainTab::Tasks);
    }
    for (bool reselect : {false, true}) {
      Scenario s(o, reselect ? MainTab::Apps : MainTab::Tasks);
      RenderLock::available = false;
      s.manager.pendingActivity = std::make_unique<Activity>();
      s.manager.pendingAction = ActivityManager::PendingAction::Replace;
      s.tap(cx, orb.y); s.expect(0, !reselect);
      assert(!s.manager.pendingActivity && s.manager.pendingAction == ActivityManager::PendingAction::None);
    }
  }
  std::printf("%s real ActivityManager::loop: queued target/repeat/gap/cancel/replacement/lock-release; exactly one feedback per newly accepted target, no replay calls\n",
              ui::kLargeScreen ? "S31" : "S3");
}

void content() {
  unsigned layouts = 0;
  for (int o = 0; o < 4; ++o) for (int theme = 0; theme < 2; ++theme) {
    UITheme::getInstance().metrics.chromeStyle = theme;
    GfxRenderer r(o);
    const auto orb = getAppsOrbRect(r);
    const int ringTop = orb.y - ORB_HALO - ORB_ACTIVE_GAP;
    for (int extraHeight : {0, 8}) {
      r.smallLineH = ui::pick(19, 24) + extraHeight;
      r.bodyLineH = ui::pick(24, 29) + extraHeight;
      r.valueLineH = ui::pick(29, 36) + extraHeight;
      TodayHomeUi today(r);
      today.layout();
      const int smallH = r.getLineHeight(SMALL_FONT_ID);
      // Real Today layout: the footer's text ends kFooterAir above the orb's active ring...
      assert(kFooterAir > 0 && today.footerRule_ + kFooterGap + smallH + kFooterAir == ringTop);
      // ...and the fixed lower half (label, time grid, kMaxRows rows) hangs from the footer.
      const int lowerH = kLabelGap + smallH + kGridGap + timegrid::height(r) + kRowsGap +
                         kMaxRows * plannerui::agendaRowHeight(r) + kGap;
      assert(today.lowerRule_ + lowerH == today.footerRule_);
      // Portrait: the focus slot keeps a positive height between the date and the lower half.
      if (o % 2 == 0) assert(today.slotRect_.y == today.dateRule_ && today.slotRect_.height > 0);
      ++layouts;
    }
    using Layer = TasksActivity::Layer;
    for (bool touch : {false, true}) for (Layer layer : {Layer::Now, Layer::Day, Layer::Month}) {
      MappedInputManager input;
      input.touch = touch;
      TasksActivity tasks(r, input);
      tasks.layer_ = layer;
      tasks.render(RenderLock(RenderLock::Mode::Try));
      // Real 事项 render: all three layers stop kBottomGap above the orb's active ring.
      assert(tasks.drawn == layer);
      assert(kBottomGap > 0 && tasks.bottom + kBottomGap == ringTop && tasks.top < tasks.bottom);
      ++layouts;
    }
  }
  std::printf("%s real Today layout + 事项 render: %u layouts, 4 orientations, 2 themes; ring clearance Today %d px, Tasks %d px\n",
              ui::kLargeScreen ? "S31" : "S3", layouts, kFooterAir, kBottomGap);
}

int main(int argc, char** argv) {
  assert(argc == 2);
  if (std::strcmp(argv[1], "routing") == 0) routing();
  else if (std::strcmp(argv[1], "queued") == 0) queued();
  else { assert(std::strcmp(argv[1], "content") == 0); content(); }
}
"""


def theme_metrics_stub():
    """Keep real Classic/Braun page geometry while replacing only the theme API."""
    fields = ("topPadding", "batteryBarHeight", "headerHeight", "contentSidePadding")
    profiles = []
    for chrome_style, name in enumerate(("BaseTheme.h", "braun/BraunTheme.h")):
        source = (ROOT / "src/components/themes" / name).read_text(encoding="utf-8")
        values = [re.search(rf"\.{field}\s*=\s*(ui::pick\(\d+,\s*\d+\))", source)[1]
                  for field in fields]
        profiles.append("{" + ", ".join(values + [str(chrome_style)]) + "}")
    return ("#pragma once\n#include \"components/UiDensity.h\"\n"
            "struct ThemeMetrics { int " + ", ".join(fields) + "; int chromeStyle = 0; };\n"
            "struct UITheme { ThemeMetrics metrics{};\n"
            "static UITheme& getInstance() { static UITheme theme; return theme; }\n"
            "const ThemeMetrics& getMetrics() const { static constexpr ThemeMetrics profiles[] = {"
            + ", ".join(profiles) + "}; return profiles[metrics.chromeStyle]; } };\n")


def source_files():
    manager = (ROOT / "src/activities/ActivityManager.cpp").read_text(encoding="utf-8")
    today = (ROOT / "src/components/TodayHomeUi.cpp").read_text(encoding="utf-8")
    tasks = (ROOT / "src/activities/home/TasksActivity.cpp").read_text(encoding="utf-8")
    def constants(source, names):
        return "\n".join(re.search(rf"constexpr int {name}\s*=\s*[^;]+;", source)[0] for name in names) + "\n"
    content_methods = constants(today, ("kDateTopGap", "kDateRuleGap", "kLabelGap", "kGridGap", "kRowsGap", "kMaxRows",
                                        "kFooterGap", "kFooterAir", "kGap"))
    content_methods += method(today, "int lineH(") + method(today, "void TodayHomeUi::layout()")
    content_methods += constants(tasks, ("kTop", "kBottomGap", "kRingGap"))
    content_methods += method(tasks, "void TasksActivity::render(RenderLock&&)")
    stubs = dict(layout.STUBS)
    stubs["MappedInputManager.h"] = INPUT
    stubs["activities/ActivityManager.h"] = MANAGER
    stubs["components/UITheme.h"] = theme_metrics_stub()
    renderer = stubs["GfxRenderer.h"].replace("enum class Kind {", "enum class EpdFontFamily { REGULAR, BOLD };\nenum class Kind { Text,")
    renderer = renderer.replace("  int orientation;", r"""
  int orientation;
  int smallLineH = 16, bodyLineH = 20, valueLineH = 24;
  void clearScreen() { count = 0; }
  template <class Mode> void displayBuffer(Mode) const {}
  int getLineHeight(int font) const { return font == 12 ? valueLineH : font == 10 ? bodyLineH : smallLineH; }
  int getTextWidth(int font, const char* text, EpdFontFamily = EpdFontFamily::REGULAR) const {
    return static_cast<int>(std::char_traits<char>::length(text)) * (font == 12 ? ui::pick(8, 10) : ui::pick(7, 9));
  }
  void drawText(int font, int x, int y, const char* text, bool = true, EpdFontFamily = EpdFontFamily::REGULAR) const {
    record(Kind::Text, {x, y, getTextWidth(font, text), getLineHeight(font)}, 0, 0, Color::Black);
  }
""")
    stubs["GfxRenderer.h"] = "#include <string>\n" + renderer
    return {**stubs, "BoardGeometry.h": layout.board_geometry(),
            "ActivityLoop.inc": "".join(method(manager, signature) for signature in (
                "bool physicalAiKeyDown(", "void ActivityManager::preemptVoiceKey(",
                "void ActivityManager::loop()", "bool ActivityManager::handleVoiceKey()",
                "void ActivityManager::voiceKeyShortPress()")),
            "ContentMethods.inc": content_methods, "ContentHarness.h": CONTENT, "check.cpp": HARNESS}


class AppsOrbIntegrationTest(unittest.TestCase):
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
        temporary = tempfile.TemporaryDirectory(prefix=".apps-orb-integration-", dir=ROOT / "test")
        cls.addClassCleanup(temporary.cleanup)
        directory = Path(temporary.name)
        for name, source in source_files().items():
            path = directory / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(source, encoding="utf-8")
        cls.executables = []
        for large in (0, 1):
            executable = directory / (f"integration-{large}" + (".exe" if os.name == "nt" and not cls.prefix else ""))
            command = cls.prefix + [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pedantic",
                                    "-fno-exceptions", "-fno-rtti", "-O2", "-DBOBO_HAS_PET_ENTRY=0",
                                    f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}",
                                    "-I", target_path(directory), "-I", target_path(ROOT / "src"),
                                    target_path(directory / "check.cpp"), "-o", target_path(executable)]
            result = subprocess.run(command, text=True, capture_output=True, timeout=120, cwd=ROOT)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            cls.executables.append(target_path(executable))

    def run_mode(self, mode):
        for large, executable in enumerate(self.executables):
            with self.subTest(density="S31" if large else "S3"):
                result = subprocess.run(self.prefix + [executable, mode], text=True, capture_output=True,
                                        timeout=30, cwd=ROOT)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                print(result.stdout, end="", flush=True)

    def test_real_global_entry_all_pages_and_orientations(self):
        self.run_mode("routing")

    def test_queued_switch_feedback_exactly_once(self):
        self.run_mode("queued")

    def test_real_content_callers_clear_maximum_ring(self):
        self.run_mode("content")


if __name__ == "__main__":
    unittest.main()
