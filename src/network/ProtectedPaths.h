#pragma once

#include <SdPaths.h>
#include <ctype.h>
#include <string.h>
#include <strings.h>

#include <string>

// Credential stores no web request (file manager, WebDAV) may read or write:
// their secrets are obfuscated with a device key, so the files must stay on
// the device. Prefix match, so the stores' temp/backup siblings are covered too.
namespace protectedpaths {

inline constexpr const char* SENSITIVE_FILES[] = {sdpaths::kWifiFile, sdpaths::kSettingsFile,
                                                  BOBO_SD_WEREAD_DIR "/session.bin",
                                                  BOBO_SD_WEREAD_DIR "/native-session.bin"};

// SdFat also opens a name by its generated 8.3 alias (".bobo" is BOBO~1, or
// BOB~1A2B when that is taken; ".crosspoint" was CROSSP~1), which no spelling
// check can map back to the long name. After the '~': a sequence number, or
// SdFat's four hex digits.
inline bool isShortAlias(const char* first, const char* last) {
  const char* tilde = static_cast<const char*>(memchr(first, '~', static_cast<size_t>(last - first)));
  if (!tilde) return false;
  const char* dot = static_cast<const char*>(memchr(first, '.', static_cast<size_t>(last - first)));
  const char* baseEnd = dot ? dot : last;
  if (tilde >= baseEnd) return false;
  const size_t tail = static_cast<size_t>(baseEnd - tilde - 1);
  bool digits = tail > 0;
  bool hex = tail == 4;
  for (const char* p = tilde + 1; p < baseEnd; ++p) {
    digits = digits && isdigit(static_cast<unsigned char>(*p));
    hex = hex && isxdigit(static_cast<unsigned char>(*p));
  }
  if (!digits && !hex) return false;
  const size_t base = static_cast<size_t>(baseEnd - first);
  const size_t ext = dot ? static_cast<size_t>(last - dot - 1) : 0;
  return base <= 8 && ext <= 3;
}

// `canon` is `dir` or a path inside it (FAT names are case-insensitive).
inline bool inside(const std::string& canon, const char* dir) {
  const size_t n = strlen(dir);
  return strncasecmp(canon.c_str(), dir, n) == 0 && (canon.size() == n || canon[n] == '/');
}

inline bool isSensitivePath(const char* path) {
  // Canonicalise first ("//", "/./" and ".." would otherwise dodge the prefix
  // match while still opening the same file).
  std::string canon;
  canon.reserve(strlen(path) + 1);
  int depth = 0;
  for (const char* seg = path; *seg;) {
    while (*seg == '/') seg++;
    const char* end = strchr(seg, '/');
    const size_t len = end ? static_cast<size_t>(end - seg) : strlen(seg);
    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      const size_t slash = canon.rfind('/');
      canon.erase(slash == std::string::npos ? 0 : slash);
      if (depth > 0) depth--;
    } else {
      // SdFat skips leading spaces and drops trailing dots and spaces when it
      // opens a name, so compare the name it would actually open.
      const char* first = seg;
      const char* last = seg + len;
      while (first < last && *first == ' ') first++;
      while (last > first && (last[-1] == '.' || last[-1] == ' ')) last--;
      // The stores sit two levels deep; an alias further down cannot reach one.
      if ((depth < 2 || (depth == 2 && strcasecmp(canon.c_str(), sdpaths::kWeReadDir) == 0)) &&
          isShortAlias(first, last))
        return true;
      if (first < last) {
        canon += '/';
        canon.append(first, static_cast<size_t>(last - first));
        depth++;
      }
    }
    seg += len;
  }
  // The data folder of the firmware before BoBo OS, when a card still has it
  // beside the current one (util/DataDirMigration.h): the same stores, all of it off-limits.
  if (inside(canon, sdpaths::kLegacyDataDir)) return true;
  if (inside(canon, sdpaths::kWeReadDir) || inside(canon, "/WeRead")) return true;
  // 闪念胶囊 recordings waiting for upload (and rejected ones) are the owner's voice.
  if (inside(canon, sdpaths::kCapsulesDir)) return true;
  // Sync logs contain private app data even before they leave the device.
  if (inside(canon, sdpaths::kSyncDir)) return true;
  // Apps keep their tokens in /.bobo/apps/<id>/state.json (and its
  // .tmp sibling); STATE~1.JSO is the same file's 8.3 alias.
  static constexpr char kAppsPrefix[] = BOBO_SD_DATA_DIR "/apps/";
  if (!strncasecmp(canon.c_str(), kAppsPrefix, sizeof(kAppsPrefix) - 1)) {
    const char* name = strrchr(canon.c_str(), '/') + 1;
    if (!strncasecmp(name, "state.json", 10) || isShortAlias(name, name + strlen(name))) return true;
  }
  for (const char* file : SENSITIVE_FILES) {
    // FAT names are case-insensitive.
    if (strncasecmp(canon.c_str(), file, strlen(file)) == 0) return true;
  }
  return false;
}

}  // namespace protectedpaths
