#pragma once

#include <bobo/net.h>
#include "activities/Activity.h"

// Manual NTP resync action. Runs a forced sync (bypassing the once-per-device debounce),
// reports success/failure, then waits for Back. If WiFi is not connected yet, it reuses the
// normal WiFi selection flow first.
class ClockSyncActivity final : public Activity {
 public:
  explicit ClockSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ClockSync", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  bool skipLoopDelay() override { return state == SYNCING; }  // the result screen waits like any page
  void render(RenderLock&&) override;

 private:
  enum State { SYNCING, SUCCESS, NO_WIFI, FAILED };
  State state = SYNCING;
  char syncedTime[16] = {0};
  // Wi-Fi stays up while the page is open and goes down on its own after it (net).
  bobo::net::Lease wifi_;

  void runSync();
  void launchWifiSelection();
  void onWifiSelectionComplete(bool connected);
};
