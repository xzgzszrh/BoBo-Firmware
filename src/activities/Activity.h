#pragma once
#include <bobo/log.h>

#include <cassert>
#include <memory>
#include <string>
#include <utility>

#include "ActivityManager.h"  // for using the ActivityManager singleton
#include "ActivityResult.h"
#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "RenderLock.h"
#include "poster/LockScreen.h"
#include "util/ScreenshotInfo.h"

class ReaderActivity;

class Activity {
  friend class ActivityManager;

 protected:
  std::string name;
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;

  ActivityResultHandler resultHandler;
  ActivityResult result;

 public:
  explicit Activity(std::string name, GfxRenderer& renderer, MappedInputManager& mappedInput)
      : name(std::move(name)), renderer(renderer), mappedInput(mappedInput) {}
  virtual ~Activity() = default;
  virtual void onEnter();
  virtual void onExit();
  // Last chance to queue activity-owned state before sleep events are drained.
  virtual void loop() {}
  // Data-driven screens can batch taps while the single framebuffer is busy.
  virtual MainTab mainTab() const { return MainTab::None; }
  // Screens of the 微信读书 app: its tabs, book pages and the reader. While one
  // is on the stack the app's session is open (see WeReadSession).
  virtual bool isWeReadApp() const { return isReaderActivity() || name.rfind("WeRead", 0) == 0; }
  // The 微信读书 tab this screen is the root of, if any.
  virtual WeReadTab wereadTab() const { return WeReadTab::None; }
  virtual bool buffersInputDuringRender() const { return false; }
  virtual bool canBatchBufferedInput() const { return false; }
  // Buffered screens only: false keeps the global long-press capture from
  // consuming a stationary hold, which would suppress the contact mid-drag
  // (sliders held still for 500 ms would stop tracking and lose the release).
  virtual bool capturesScreenLongPress() const { return true; }

  virtual void render(RenderLock&&) {}

  // If immediate is true, the update will be triggered immediately.
  // Otherwise, it will be deferred until the end of the current loop iteration.
  virtual void requestUpdate(bool immediate = false);

  // Request an immediate render and block until it completes.
  virtual void requestUpdateAndWait();

  virtual bool skipLoopDelay() { return false; }
  virtual bool preventAutoSleep() { return false; }
  // Exclusive storage activities suspend global controls and normal activity
  // transitions so no filesystem code races a raw SD-card owner.
  virtual bool requiresExclusiveStorageLoop() const { return false; }
  virtual bool isReaderActivity() const { return false; }
  virtual const ReaderActivity* grantedReader() const { return nullptr; }
  // The lock screen this screen provides when the device sleeps with it in
  // front (poster/LockScreen.h): none lets 画报 decide; the reader keeps the
  // sleep-screen setting (cover, Quick Resume...).
  virtual LockScreen lockScreen() const { return isReaderActivity() ? LockScreen::system() : LockScreen::none(); }
  virtual bool isReadingTextVisible() const { return false; }
  // API 8: the keys an app screen in front borrows (ElfAppActivity / LuaAppActivity; ButtonService
  // arbitrates). ActivityManager hands it to the input every pass; owner 0 = none.
  virtual void buttonClaim(uint32_t& owner, uint16_t& keys, uint8_t& gestures) const {
    owner = 0;
    keys = 0;
    gestures = 0;
  }
  // Returns true when the activity schedules its own forced refresh.
  virtual bool handleForcedRefresh() { return false; }
  virtual bool isHomeActivity() const { return false; }
  virtual bool handleHomeGesture() { return false; }
  // True keeps the global chrome input (status-bar tap, top-edge swipe, the AI
  // key) off while this screen is current; long Back and Home still work.
  virtual bool suppressesGlobalInput() const { return false; }
  // Width of the left-edge back-swipe band (MappedInputManager::wasBackGesture)
  // as a fraction of the screen width; negative = the system default (25 %).
  // Light apps narrow it so that full-screen swipes stay theirs.
  virtual float backEdgeFraction() const { return -1.0f; }
  // True also takes a flat leftward swipe from the right edge as Back (util/EdgeBack.h, as on
  // the SiFli port). Only screens that never page with horizontal swipes (the lists) say so.
  virtual bool rightEdgeBack() const { return false; }
  // True when the screen gives Confirm a hold of its own (keyboard clear-all,
  // ...): without a voice route the AI key then leaves Confirm to it untouched.
  virtual bool ownsConfirmHold() const { return false; }
  // True while the page acts on a long Back itself (button-board keyboard: long 删除 leaves it),
  // so the global long-Back-goes-home does not fire.
  virtual bool ownsBackHold() const { return false; }
  // The capsule this screen shows (a 胶囊仓 capture id or an item id, a UUID): a capsule
  // recording started here (the AI key's hold, the arc menu) adds to it instead of making
  // a new capsule (ai/CapsuleRecorder.h). nullptr: a new capsule.
  virtual const char* capsuleRef() const { return nullptr; }
  // What the screen calls that capsule (its title or first words) for the recording's 追加到：…; nullptr: 这条胶囊.
  virtual const char* capsuleTitle() const { return nullptr; }
  // The thumb-arc quick menu may open over this screen: its arc swipe and Up+Down
  // together. Screens that own their swipes or keys (light / native apps, games, text input, the control center)
  // return false; screens that suppress global input never get it either.
  virtual bool allowsArcMenu() const { return true; }
  virtual ScreenshotInfo getScreenshotInfo() const { return {}; }

  // Start a new activity without destroying the current one
  // Note: requestUpdate() will be invoked automatically once resultHandler finishes
  void startActivityForResult(std::unique_ptr<Activity>&& activity, ActivityResultHandler resultHandler);

  // Set the result to be passed back to the previous activity when this activity finishes
  void setResult(ActivityResult&& result);

  // Finish this activity and return to the previous one on the stack (if any)
  static void finish();

  // Convenience method to facilitate API transition to ActivityManager
  // TODO: remove this in near future
  static void onGoHome();
  static void onSelectBook(const std::string& path);
};
