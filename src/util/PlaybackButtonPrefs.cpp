#include "PlaybackButtonPrefs.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>

#include "CrossPointSettings.h"
#include <bobo/time.h>
namespace playbackButtonPrefs {
namespace {
constexpr uint32_t kQuietMs = 750;
constexpr uint32_t kRetryMs = 10000;
uint32_t since = 0, waitMs = 0;  // zero wait means clean
}  // namespace

void changed() {
  since = bobo::time::millis();
  // New keys extend the quiet period, but don't accelerate retries on a failing card.
  if (!waitMs) waitMs = kQuietMs;
}

bool flush() {
  if (!waitMs) return true;
  // beginUsbDrive detaches the filesystem (ready == false) until restart.
  if (bobo::storage::ready() && SETTINGS.saveToFile()) {
    waitMs = 0;
    return true;
  }
  since = bobo::time::millis();
  waitMs = kRetryMs;
  return false;
}

void tick() {
  if (waitMs && static_cast<uint32_t>(bobo::time::millis() - since) >= waitMs) flush();
}
}  // namespace playbackButtonPrefs
