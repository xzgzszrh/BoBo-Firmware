#pragma once
// Stand-in for src/CrossPointSettings.h: the font-name fields at their real size (64 bytes).
struct CrossPointSettings {
  static constexpr const char* DEFAULT_SD_FONT_FAMILY = "";
  char sdFontFamilyName[64] = "";
  char latinFontFamilyName[64] = "";
  bool resetReaderFont() { return true; }
  bool saveToFile() { return true; }
  static CrossPointSettings& getInstance() {
    static CrossPointSettings settings;
    return settings;
  }
};
#define SETTINGS CrossPointSettings::getInstance()
