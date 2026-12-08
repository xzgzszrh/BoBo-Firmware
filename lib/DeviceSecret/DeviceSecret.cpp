#include "DeviceSecret.h"

#include <Logging.h>
#include <esp_random.h>
#include <bobo/kv.h>

#include <cstring>
#include <mutex>

bool deviceSecret(uint8_t (&out)[32]) {
  static uint8_t secret[32];
  static bool loaded = false;
  static std::mutex lock;  // web-server task and reader can both ask first
  std::lock_guard<std::mutex> guard(lock);

  // A failure is not cached: the next call retries.
  if (!loaded) {
    bobo::storage::kv::Handle handle;
    if (bobo::storage::kv::open("devid", bobo::storage::kv::ReadWrite, &handle) == bobo::storage::kv::kOk) {
      size_t stored = sizeof(secret);
      const bobo::storage::kv::Err err = bobo::storage::kv::get_blob(handle, "secret", secret, &stored);
      if (err == bobo::storage::kv::kOk) {
        loaded = stored == sizeof(secret);
      } else if (err == bobo::storage::kv::kNotFound) {
        // Only a missing secret is created. Any other read error leaves the
        // stored one alone: replacing it would orphan every wrapped book key.
        esp_fill_random(secret, sizeof(secret));
        loaded = bobo::storage::kv::set_blob(handle, "secret", secret, sizeof(secret)) == bobo::storage::kv::kOk && bobo::storage::kv::commit(handle) == bobo::storage::kv::kOk;
      }
      bobo::storage::kv::close(handle);
    }
    if (!loaded) {
      LOG_ERR("DSEC", "Device secret unavailable");
      return false;
    }
  }
  memcpy(out, secret, sizeof(out));
  return true;
}
