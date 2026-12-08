#pragma once

#include "apps/AppInUse.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <atomic>
#include <memory>
#include <string>

#include "activities/Activity.h"
#include "apps/AppServices.h"
#include "apps/lua/LightAppGestures.h"

namespace apps::lua {
class LuaSession;
}

// Hosts a light app (轻应用, app.json "runtime": "lua", app-sdk/docs/API7.md):
// main.lua runs in the BoboLua VM on its own task (stack in PSRAM, VM heap in
// a capped PSRAM arena) and draws through apps::lua::LuaGfxCanvas while it
// holds the display. Input arrives as events; panel refreshes run here on the
// main loop. Any failure (error, budget, memory) ends the session and shows
// an error page that returns to the launcher; nothing reboots.
class LuaAppActivity final : public Activity {
 public:
  // API 8: launch = the book it opens as reading engine / its home entry (start(ctx)).
  LuaAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId,
                 apps::LaunchContext launch = {});
  ~LuaAppActivity() override;
  // API 8: borrowed keys (bobo.buttons.claim) and reading time while the app's text shows.
  void buttonClaim(uint32_t& owner, uint16_t& keys, uint8_t& gestures) const override;
  bool isReadingTextVisible() const override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // The system back swipe only from the leftmost 5 % (API7.md §3): full-screen
  // swipe games keep the rest. The Back key is unchanged.
  float backEdgeFraction() const override { return lightapp::kBackEdgeFrac; }
  bool allowsArcMenu() const override { return false; }  // light apps and games own their swipes and keys

  static LuaAppActivity* current() { return current_; }
  const std::string& appId() const { return appId_; }
  bool appRunning() const;
  // Ask the app to stop (dev protocol app.stop / app.run of another app).
  void requestExit();

 private:
  friend class apps::lua::LuaSession;
  static LuaAppActivity* current_;
  void postInput();
  void pollKey(int button, uint8_t key);
  void postClaimedKeys();

  std::string appId_;
  apps::LaunchContext launch_;
  apps::AppInUse inUse_{appId_};
  std::string error_;   // error page title (i18n)
  std::string detail_;  // error page detail (developer text)
  apps::lua::LuaSession* session_ = nullptr;
  bool firstRenderDone_ = false;
  bool visible_ = true;
  uint32_t keyDownSince_[2] = {0, 0};
  bool keyLongSent_[2] = {false, false};
  uint32_t backHeldSince_ = 0;
};
