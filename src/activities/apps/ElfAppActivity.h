#pragma once

#include "apps/AppInUse.h"

#include <bobo/appabi.h>
#include <bobo/os.h>

#include <atomic>
#include <memory>
#include <string>

#include "activities/Activity.h"
#include "apps/AppServices.h"

namespace apps {
class AuthInbox;
}

// Hosts an ELF app (app-sdk/include/bobo_app.h): loads app.elf into PSRAM,
// runs app_main on its own task and feeds it input events. The app draws
// through the host API while it holds the display; keyboard requests are
// served here on the main loop.
class ElfAppActivity final : public Activity {
 public:
  // API 8: launch = the book it opens as reading engine / its home entry (argv[2], argv[3]).
  ElfAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId,
                 apps::LaunchContext launch = {});
  ~ElfAppActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // bobo_keep_awake: an app playing audio keeps the device up.
  bool preventAutoSleep() override { return keepAwake_.load() && running_.load(); }
  bool allowsArcMenu() const override { return false; }  // native apps own their swipes and keys
  // API 8: reading time counts while the app says its text shows and its frame is on the glass.
  bool isReadingTextVisible() const override;
  void buttonClaim(uint32_t& owner, uint16_t& keys, uint8_t& gestures) const override {
    services_.buttonClaim(owner, keys, gestures);
  }
  // bobo_buttons_claim(BOBO_CLAIM_NARROW_BACK_EDGE): the back swipe only from the leftmost 5 %.
  float backEdgeFraction() const override;
  apps::AppServices& services() { return services_; }
  MappedInputManager& input() { return mappedInput; }

  // --- host API, called on the app task (see ElfHostApi.cpp) ---------------
  struct Event {
    int type, button, x, y, dx, dy;
  };
  static ElfAppActivity* current() { return current_; }
  const std::string& appId() const { return appId_; }
  GfxRenderer& gfx() { return renderer; }
  bool waitEvent(Event& ev, uint32_t timeoutMs);
  bool keyboard(const char* title, const char* initial, std::string& out, bool password);
  // Takes the display for the app until endFrame() (bobo_refresh). False when
  // another screen (control center, AI sheet) covers the app: the frame's
  // drawing is dropped and the app gets BOBO_EV_REDRAW once it shows again.
  bool beginFrame();
  void endFrame();
  int authInboxOpen(const char* expectedState, char* redirectUri, size_t cap);
  int authInboxPoll(int handle, char* code, size_t cap);
  void authInboxClose(int handle);
  // API 4. Any task: queues an event for the app (audio notifications).
  void postEvent(int type, int button);
  void setKeepAwake(bool on) { keepAwake_ = on; }
  // True once after another screen covered the app (its pixels left the panel).
  bool takeCovered() { return covered_.exchange(false); }
  // Has the main loop free PSRAM (MemoryReclaim::ensurePsram) and waits for it.
  bool reclaimPsram(size_t largestBlock, size_t totalFree);

  // --- dev protocol (src/debug/DevProtocol.cpp), main loop -------------------
  // Asks the app to return from app_main, as a long Back press does
  // (BOBO_EV_EXIT); the screen closes once it has.
  void requestExit();
  bool appRunning() const { return running_.load(); }
  // The load error shown on the screen (empty while loading or running).
  const std::string& loadError() const { return error_; }
  // How the last app task ended; count goes up once per app run.
  struct ExitInfo {
    std::string id;
    int code = 0;
    uint32_t stackLeft = 0;
    bool forced = false;  // stopped by the host after the grace period
    uint32_t count = 0;
  };
  static const ExitInfo& lastExit() { return lastExit_; }

 private:
  enum class Frame : uint8_t { None, Drawing, Hidden };

  static void taskMain(void* arg);
  bool load();
  void unload();
  void post(const Event& ev);
  // Audio, open TF card files, keep-awake: whatever the app left behind.
  void releaseHostResources();

  static ElfAppActivity* current_;
  static ExitInfo lastExit_;
  void recordExit(bool forced);
  void postClaimedKeys();
  std::string appId_;
  apps::AppServices services_;
  apps::AppInUse inUse_{appId_};
  std::string error_;
  std::unique_ptr<bobo::appabi::Module> elf_;
  std::unique_ptr<apps::AuthInbox> authInbox_;  // allocated only while this app uses local OAuth
  bool loaded_ = false;
  bool musicPickerOffered_ = false;  // only the pinned, actually loaded music image
  bobo::os::TaskHandle task_ = nullptr;
  bobo::os::QueueHandle events_ = nullptr;
  std::atomic<bool> running_{false};
  std::atomic<bool> exitRequested_{false};
  std::atomic<bool> keepAwake_{false};
  std::atomic<bool> covered_{false};
  std::unique_ptr<RenderLock> frame_;  // owned by the app task between draws and refresh
  Frame frameState_ = Frame::None;     // app task only

  // Keyboard handoff: the app task waits on keyboardDone_ while the main loop
  // shows KeyboardEntryActivity.
  bobo::os::SemaphoreHandle keyboardDone_ = nullptr;
  std::atomic<bool> keyboardRequested_{false};
  bool keyboardOpen_ = false;
  std::string kbTitle_, kbText_;
  bool kbPassword_ = false;
  bool kbAccepted_ = false;
  // PSRAM handoff: the same pattern for MemoryReclaim (main task only).
  bobo::os::SemaphoreHandle reclaimDone_ = nullptr;
  std::atomic<bool> reclaimRequested_{false};
  size_t reclaimLargest_ = 0, reclaimTotal_ = 0;
  bool reclaimOk_ = false;
  uint32_t backHeldSince_ = 0;
  std::atomic<bool> firstRender_{true};  // the app paints its first screen unasked
  // Written by the app task before running_ drops; read on the main loop.
  int exitCode_ = 0;
  uint32_t stackLeft_ = 0;
  bool exitRecorded_ = false;
};
