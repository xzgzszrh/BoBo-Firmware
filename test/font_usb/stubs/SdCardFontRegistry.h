#pragma once
// Stand-in for lib/EpdFont/SdCardFontRegistry.h: no card.
#include <string>

struct SdCardFontFamilyInfo {
  std::string name;
  std::string displayName;
};

class SdCardFontRegistry {
 public:
  static constexpr const char* FONTS_DIR_HIDDEN = "/.fonts";
  static constexpr const char* FONTS_DIR_VISIBLE = "/fonts";
  static const char* findFamilyRoot(const char*) { return nullptr; }
  static const char* defaultWriteRoot() { return FONTS_DIR_HIDDEN; }
  bool discover() { return false; }
  const SdCardFontFamilyInfo* findFamily(const std::string&) const { return nullptr; }
};
