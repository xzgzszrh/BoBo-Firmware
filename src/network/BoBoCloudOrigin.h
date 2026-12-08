#pragma once

#include "BoBoVersion.h"
#include <SdPaths.h>
#include <string>
#include <string_view>

namespace bobocloud::origin {
// BoBoVersion.h supplies one generated, validated policy. Never fall back to another origin's identity.
inline constexpr char kvNamespace[] = BOBO_CLOUD_KV_NAMESPACE;
static_assert(sizeof(kvNamespace) <= 16, "NVS namespaces are at most 15 bytes");
inline constexpr bool configured = BOBO_CLOUD_URL[0] && BOBO_CLOUD_HOST[0] && kvNamespace[0];
// RadioWire is port-443-only. A configured API origin is not itself a grant to send a media bearer.
inline constexpr bool mediaResolve = configured && BOBO_CLOUD_MEDIA_RESOLVE == 1 && BOBO_CLOUD_PORT == 443;

// The on-card image must follow the same scope as its NVS avatarDl marker.
inline std::string avatarCacheDir() {
  if (!configured) return {};
  if (std::string_view(kvNamespace) == "bobo") return sdpaths::kAvatarDir;
  return std::string(sdpaths::kAvatarDir) + "-" + kvNamespace;
}
}  // namespace bobocloud::origin
