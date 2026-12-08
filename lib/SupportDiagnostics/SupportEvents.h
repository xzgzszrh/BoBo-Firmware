#pragma once
#include <cstddef>
#include <cstdint>

namespace support {
// No raw-string entry point: arbitrary HTTP errors, JSON, cookies, names,
// addresses and encoded URLs cannot enter this ring at all.
enum class Event : uint8_t {
  Opened,
  CapabilitiesOk,
  CapabilitiesFailed,
  UploadOk,
  UploadFailed,
  Cancelled,
  UsbExport,
  SessionLoaded,
  SessionMissing,
  SessionInvalid,
  SessionDecodeFailed,
  SessionSaved,
  SessionSaveFailed,
  SessionCleared,
  SkillResult
};
const char* eventText(Event event);
void record(Event event);
void recordSkillResult(int httpStatus, int errorCode);
size_t copyEventLog(char* out, size_t capacity);
}  // namespace support
