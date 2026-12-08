#include "SupportEvents.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)

#include <cstdio>
#include <mutex>
#include <bobo/time.h>
namespace support {
namespace {
struct Entry {
  uint32_t ms;
  Event event;
  int http;
  int error;
};
// 256 bytes, boot-only. No persistence of logs or credentials.
Entry events[16]{};
size_t head = 0, count = 0;
bool overwritten = false;
int lastHttp = 0, lastError = 0;
bool skillTested = false;
std::mutex mutex;
void append(Event event, int http, int error) {
  events[head] = {static_cast<uint32_t>(bobo::time::millis()), event, http, error};
  head = (head + 1) % 16;
  if (count < 16)
    ++count;
  else
    overwritten = true;
}
}  // namespace
const char* eventText(Event event) {
  switch (event) {
    case Event::Opened:
      return "support.opened";
    case Event::CapabilitiesOk:
      return "support.capabilities_ok";
    case Event::CapabilitiesFailed:
      return "support.capabilities_failed";
    case Event::UploadOk:
      return "support.upload_ok";
    case Event::UploadFailed:
      return "support.upload_failed";
    case Event::Cancelled:
      return "support.cancelled";
    case Event::UsbExport:
      return "support.usb_export";
    case Event::SessionLoaded:
      return "weread.session.loaded";
    case Event::SessionMissing:
      return "weread.session.missing";
    case Event::SessionInvalid:
      return "weread.session.invalid_or_io_error";
    case Event::SessionDecodeFailed:
      return "weread.session.decode_failed";
    case Event::SessionSaved:
      return "weread.session.saved";
    case Event::SessionSaveFailed:
      return "weread.session.save_failed";
    case Event::SessionCleared:
      return "weread.session.cleared";
    case Event::SkillResult:
      return "skill.result";
  }
  return "unknown";
}
void record(Event event) {
  std::lock_guard<std::mutex> lock(mutex);
  append(event, 0, 0);
}
void recordSkillResult(int httpStatus, int errorCode) {
  std::lock_guard<std::mutex> lock(mutex);
  lastHttp = httpStatus >= 100 && httpStatus <= 599 ? httpStatus : -1;
  lastError = errorCode >= -99999 && errorCode <= 99999 ? errorCode : -1;
  skillTested = true;
  append(Event::SkillResult, lastHttp, lastError);
}
size_t copyEventLog(char* out, size_t capacity) {
  if (!out || capacity < 2) return 0;
  std::lock_guard<std::mutex> lock(mutex);
  const int header =
      snprintf(out, capacity,
               "policy=structured-events-only; rawLogs=excluded; truncated=%s; activeNetworkProbe=not-run\n"
               "skill.observed=%d http=%d error=%d\n",
               overwritten ? "true" : "false", skillTested, lastHttp, lastError);
  if (header < 0 || static_cast<size_t>(header) >= capacity) {
    out[0] = '\0';
    return 0;
  }
  size_t used = header;
  for (size_t i = 0; i < count; ++i) {
    const auto& e = events[(head + 16 - count + i) % 16];
    const int n = snprintf(out + used, capacity - used, "%lu %s http=%d error=%d\n", static_cast<unsigned long>(e.ms),
                           eventText(e.event), e.http, e.error);
    if (n < 0 || static_cast<size_t>(n) >= capacity - used) {
      out[0] = '\0';
      return 0;
    }
    used += n;
  }
  return used;
}
}  // namespace support
