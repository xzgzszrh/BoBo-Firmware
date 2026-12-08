#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "apps/AppRegistry.h"

class GfxRenderer;
namespace freeink {
struct Icon;
}

// What an app looks like on a launcher key (应用 tab, the Today page's 最近应用
// row): a built-in's Lucide glyph, an installed app's icon.bin, else the
// first character of its name.
namespace appicon {

// 1 bpp, rows MSB-first, bit 0 = ink (an app's icon.bin after its header).
struct Bitmap {
  uint16_t w = 0, h = 0;
  std::vector<uint8_t> bits;
};

// The launcher glyph of a built-in, nullptr for installed apps.
const freeink::Icon* builtinGlyph(apps::Builtin kind);
// First UTF-8 character of `text`.
void firstChar(const char* text, char (&out)[8]);
// Reads /.bobo/apps/<id>/icon.bin ("BOBOICN1", u16 w, u16 h, bits);
// false when missing, malformed or larger than maxPx on a side.
bool loadIcon(const std::string& id, int maxPx, Bitmap& out);
// The same for an icon file anywhere (the store's icon cache).
bool loadIconFile(const std::string& path, int maxPx, Bitmap& out);

// A round launcher key of diameter d centred on (cx, cy) with the app's face,
// and its name centred under it within labelWidth. Returns the label's bottom.
int drawKey(const GfxRenderer& renderer, const apps::AppInfo& app, const Bitmap* icon, int cx, int cy, int d,
            int labelWidth, bool focused);

// The disc alone, for an app known by name (store rows and pages): glyph,
// else icon, else the first character of name in letterFont (0 = UI_12).
void drawDisc(const GfxRenderer& renderer, const char* name, const freeink::Icon* glyph, const Bitmap* icon, int cx,
              int cy, int d, bool focused, int letterFont = 0);

}  // namespace appicon
