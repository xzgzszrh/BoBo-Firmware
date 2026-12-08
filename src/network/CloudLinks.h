#pragma once

#include <string>
#include <string_view>

#include "BoBoVersion.h"

// The build supplies either a validated HTTPS origin (no trailing slash) or "".
namespace cloudlinks {
inline constexpr bool enabled = BOBO_CLOUD_URL[0] != '\0';

// Reject ambiguous or non-web references. This is NOT an authorization check:
// a valid absolute URL from a catalog can still name an unrelated HTTPS origin.
inline bool clean(std::string_view ref) {
  for (unsigned char c : ref)
    if (c <= ' ' || c == 0x7f || c == '\\') return false;
  return true;
}

inline bool absoluteHttps(std::string_view url) {
  if (url.substr(0, 8) != "https://" || !clean(url)) return false;
  const auto authority = url.substr(8, url.find_first_of("/?#", 8) - 8);
  return !authority.empty() && authority.front() != ':' && authority.find('@') == authority.npos;
}

// Only an origin-relative path can construct a cloud endpoint. Use this, never
// an absolute URL from a response or cache, for a request with device headers.
inline std::string endpoint(std::string_view path) {
  if (!enabled || path.empty() || path.front() != '/' || path.substr(0, 2) == "//" || !clean(path)) return {};
  return std::string(BOBO_CLOUD_URL).append(path.data(), path.size());
}

// Public/signed resources only; no headers or credentials from the cloud origin.
inline std::string publicLink(std::string_view ref) {
  if (!enabled) return {};
  return absoluteHttps(ref) ? std::string(ref) : endpoint(ref);
}
}  // namespace cloudlinks
