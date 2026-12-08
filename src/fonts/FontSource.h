#pragma once

#include "network/CloudLinks.h"

namespace fontsource {
#ifdef FONT_MANIFEST_URL
inline constexpr const char* manifest = cloudlinks::enabled ? FONT_MANIFEST_URL : "";
#else
inline constexpr const char* manifest = cloudlinks::enabled ? BOBO_CLOUD_URL "/api/fonts/v2/fonts.json" : "";
#endif
inline bool enabled() { return cloudlinks::enabled && cloudlinks::absoluteHttps(manifest); }

// File names are appended to this prefix: require a path so a file name cannot
// become part of the authority. HTTPS CDNs remain usable, without a device token.
inline bool usableBase(std::string_view base) {
  const auto path = base.find_first_of("/?#", 8);
  return enabled() && cloudlinks::absoluteHttps(base) && path != base.npos && base[path] == '/';
}

// Store provenance together with the public address. A legacy bare URL, another
// cloud (including a different port) or another manifest cannot trigger a fetch.
inline std::string cachePrefix() { return std::string(BOBO_CLOUD_URL) + "\n" + manifest + "\n"; }
inline std::string packBase(const std::string& base) { return usableBase(base) ? cachePrefix() + base : ""; }
inline std::string unpackBase(std::string_view record) {
  if (!enabled() || record.empty()) return {};
  const auto prefix = cachePrefix();
  if (record.substr(0, prefix.size()) != prefix) return {};
  const auto base = record.substr(prefix.size());
  return usableBase(base) ? std::string(base) : "";
}
}  // namespace fontsource
