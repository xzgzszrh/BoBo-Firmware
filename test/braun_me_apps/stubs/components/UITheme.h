#pragma once
// Host double: the active theme is Braun with its real metrics.
#include "components/themes/braun/BraunTheme.h"

class UITheme {
 public:
  static UITheme& getInstance() {
    static UITheme theme;
    return theme;
  }
  const ThemeMetrics& getMetrics() const { return BraunMetrics::values; }
};
