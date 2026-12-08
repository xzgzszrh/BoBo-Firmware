#pragma once
#include <cstring>

namespace WeReadNativeProtocol {
inline constexpr char HOST[] = "https://i.weread.qq.com";
inline constexpr char USER_AGENT[] = "WeRead/1.0.0 WRBrand/remarkable wr_eink";
inline constexpr char CHANNEL[] = "wechat_wx-2001-android-100-weread";
// The official client's built-in fallback name is recognized by device management.
inline constexpr char DEVICE_NAME[] = "reMarkable";
inline bool allowedPath(const char* path) {
  static constexpr const char* paths[] = {
      "/web/getuid",           "/web/getlogininfo", "/weblogin",   "/book/getProgress", "/book/chapterInfos",
      "/book/chapterdownload", "/book/read",        "/shelf/sync", "/shelf/syncbook",   "/shelf/add"};
  if (!path) return false;
  for (const auto* allowed : paths) {
    const size_t n = std::strlen(allowed);
    if (!std::strncmp(path, allowed, n) && (path[n] == '\0' || path[n] == '?')) return true;
  }
  return false;
}
}  // namespace WeReadNativeProtocol
