#pragma once
// Host double: the primitives only ask whether a font scan is running.
class FontCacheManager {
 public:
  bool isScanning() const { return false; }
};
