#pragma once

#include <SdPaths.h>
#include <string_view>

#include "apps/WeReadInstall.h"

namespace reading {
inline bool pathEqualsFold(std::string_view a, std::string_view b) {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i])) return false;
  return true;
}

// Only the firmware's private roots imply ownership. The public /WeRead
// folder can contain the user's own files, including plausible export names.
inline bool isPrivateWeReadPath(std::string_view path) {
  for (std::string_view root : {BOBO_SD_WEREAD_DIR, BOBO_SD_LEGACY_DATA_DIR "/weread"}) {
    if (pathEqualsFold(path.substr(0, root.size()), root) && (path.size() == root.size() || path[root.size()] == '/'))
      return true;
  }
  return false;
}

bool ownedLegacyWeReadBook(std::string_view path);
inline bool isWeReadBookPath(std::string_view path) {
  return isPrivateWeReadPath(path) || ownedLegacyWeReadBook(path);
}
inline bool bookPathAvailable(std::string_view path) { return weread::installed() || !isWeReadBookPath(path); }
}  // namespace reading
