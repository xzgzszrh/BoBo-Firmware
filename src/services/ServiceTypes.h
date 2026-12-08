#pragma once

#include <stdint.h>

namespace bobo::svc {

// Assigned by the host, never supplied by an ELF/Lua app. Zero is invalid.
using OwnerId = uint32_t;

enum class Result : int32_t {
  Ok = 0,
  Invalid = -1,
  Denied = -2,
  Busy = -3,
  Unsupported = -4,
  NotFound = -5,
  NoSpace = -6,
  NotReady = -7,
  Io = -8,
};

// API7.md §2: never expose an internal Result's underlying value to an app.
constexpr int32_t api7Status(Result result) {
  switch (result) {
    case Result::Ok: return 0;
    case Result::Unsupported:
    case Result::NotReady: return -1;  // unavailable
    case Result::Denied: return -2;
    case Result::Invalid: return -3;
    case Result::Busy: return -4;
    case Result::Io: return -5;
    case Result::NoSpace: return -6;
    case Result::NotFound: return -7;  // stale or consumed handle
  }
  return -1;
}

}  // namespace bobo::svc
