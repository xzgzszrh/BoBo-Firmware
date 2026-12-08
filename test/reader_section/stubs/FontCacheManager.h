#pragma once

// Host stand-in: the fixture renderer has no SD font caches to shed before a build.
class FontCacheManager {
 public:
  void releaseSdFontCaches() {}
};
