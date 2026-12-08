#pragma once

#include <string>
#include <string_view>

#include "services/ServiceTypes.h"

// Firmware only. Call on a worker for one explicitly selected radio/episode ID, never for browsing.
// The result is not an app grant. The executor must independently recheck the user action, account
// scope/generation, privileges, and the media TLS/actual peer; it must not forward a cloud bearer.
namespace media::sources {
struct Resolved {
  std::string url, host;
};
// Preferred on the device: caller-owned storage, usable default-constructed even without C++
// exceptions. No heap growth, no idle/static pool. Members are NUL-terminated, empty on error.
struct FixedResolved {
  char url[513]{}, host[254]{};
};
bobo::svc::Result resolve(const std::string& id, uint32_t generation, FixedResolved& out);
// Same transaction and validation. In no-exception firmware strings cannot safely grow: if
// existing capacity doesn't fit, returns NoSpace. Do NOT reserve fallibly on behalf of this
// adapter; use FixedResolved instead. Both strings are cleared on every failure.
bobo::svc::Result resolve(const std::string& id, uint32_t generation, Resolved& out);

namespace detail {  // Used by the fixed-origin BoBoCloud transport, not an executor API.
struct Destination {
  FixedResolved* fixed;
  Resolved* strings;
};
bool validId(std::string_view id);
bobo::svc::Result decode(std::string_view id, std::string_view reply, Destination to);
}  // namespace detail
}  // namespace media::sources
