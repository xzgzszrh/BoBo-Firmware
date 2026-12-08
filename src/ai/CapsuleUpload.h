#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "ai/CapsuleRecorder.h"

// What one capsule upload says about itself, from the SD file's name alone (CapsuleQueue.h):
// a capture recorded offline goes up after any number of reboots exactly as it was recorded,
// the capsule it adds to included. Pure (no SD, no network): test/capsule_ask runs it on the host.
//
// capture-audio headers (cloud docs/API.md 6.6):
//   X-Capture-Id, X-Capture-Started-At, X-Capture-Duration-Ms   always
//   X-Capture-Intent: journal          `<base>.jcap` (瞬间's narration, moments/MomentStore.h)
//   X-Capture-Ref: <capsule or item>   `<base>@<ref>.bcap`: recorded while a capsule was on screen
//                                      (Activity::capsuleRef(): a 胶囊仓 capture, an item's conversation
//                                      or page); the cloud appends the words to that item's conversation,
//                                      an unknown or not-yet-item ref makes a new capsule.
namespace voice::capsule {

using UploadHeader = std::pair<const char*, std::string>;

inline bool nameEndsWith(const char* name, const char* suffix) {
  if (!name) return false;
  const size_t n = strlen(name), s = strlen(suffix);
  return n >= s && strcmp(name + n - s, suffix) == 0;
}

// Length of the part of a recording's name (or path's last component) its upload id is made
// of: without ".bcap" / ".jcap" and without the "@<ref>" of an addition.
inline size_t uploadBaseLen(const char* name) {
  if (!name) return 0;
  size_t base = strlen(name);
  if (nameEndsWith(name, ".bcap") || nameEndsWith(name, ".jcap")) base -= 5;
  char ref[kRefLen + 1];
  if (refOfName(name, ref)) base -= 1 + kRefLen;
  return base;
}

// The X-Capture-* headers of the capture-audio POST of SD file `file` (a path or a name).
inline std::vector<UploadHeader> uploadHeaders(const char* file, const char* captureId, const uint64_t startedAtMs,
                                               const uint32_t durationMs) {
  std::vector<UploadHeader> out;
  out.reserve(5);
  char number[24];
  out.emplace_back("X-Capture-Id", captureId ? captureId : "");
  snprintf(number, sizeof(number), "%llu", static_cast<unsigned long long>(startedAtMs));
  out.emplace_back("X-Capture-Started-At", number);
  snprintf(number, sizeof(number), "%u", static_cast<unsigned>(durationMs));
  out.emplace_back("X-Capture-Duration-Ms", number);
  if (nameEndsWith(file, ".jcap")) out.emplace_back("X-Capture-Intent", "journal");
  char ref[kRefLen + 1];
  if (refOfName(file, ref)) out.emplace_back("X-Capture-Ref", ref);
  return out;
}

}  // namespace voice::capsule
