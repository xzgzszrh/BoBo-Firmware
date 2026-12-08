#include "LuaGfxCanvas.h"

#include <GfxRenderer.h>
#include <Utf8.h>

#include <cstring>

#include "components/icons/listIcons.h"
#include "components/icons/readerMenuIcons.h"
#include "fontIds.h"

namespace apps::lua {
namespace {

using bobolua::Font;
using bobolua::Ink;

int fontId(const Font font) {
  switch (font) {
    case Font::Small:
      return SMALL_FONT_ID;
    case Font::Title:
      return UI_12_FONT_ID;
    case Font::Digits:
      return DIGITS_STAT_FONT_ID;
    case Font::DigitsLarge:
      return DIGITS_DATE_FONT_ID;
    default:
      return UI_10_FONT_ID;
  }
}

EpdFontFamily::Style style(const bool bold) { return bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR; }

bool black(const Ink ink) { return ink != Ink::White; }

Color color(const Ink ink) {
  switch (ink) {
    case Ink::White:
      return Color::White;
    case Ink::LightGray:
      return Color::LightGray;
    case Ink::DarkGray:
      return Color::DarkGray;
    default:
      return Color::Black;
  }
}

// System icons a light app may draw by name: the list set (32 px on the
// 3.97", 40 px on the 4.7") and a few reader-menu glyphs.
struct NamedIcon {
  const char* name;
  const freeink::Icon* icon;
};
const NamedIcon kIcons[] = {
    {"folder", &icon_folder_40},     {"file", &icon_file_40},       {"file-text", &icon_file_text_40},
    {"image", &icon_image_40},       {"book", &icon_book_40},       {"library", &icon_library_40},
    {"blocks", &icon_blocks_40},     {"sun", &icon_sun_40},         {"moon", &icon_moon_40},
    {"upload", &icon_upload_40},     {"download", &icon_download_40}, {"bookmark", &icon_bookmark_40},
    {"refresh", &icon_refresh_cw_40}, {"square", &icon_checkbox_off_40}, {"home", &icon_home_40},
    {"settings", &icon_settings_40}, {"wifi", &icon_wifi_40},       {"more", &icon_rmenu_more},
    {"menu", &icon_rmenu_contents},  {"trash", &icon_rmenu_trash},  {"back", &icon_rmenu_back},
    {"notes", &icon_rmenu_notes},
};

const freeink::Icon* findIcon(const char* name) {
  if (!name) return nullptr;
  for (const auto& i : kIcons)
    if (!strcmp(i.name, name)) return i.icon;
  return nullptr;
}

}  // namespace

void LuaGfxCanvas::info(bobolua::ScreenInfo& out) {
  out.width = renderer_.getScreenWidth();
  out.height = renderer_.getScreenHeight();
  out.scalePercent = config_.scalePercent;
  out.statusBarHeight = config_.statusBarHeight;
  out.touch = config_.touch;
  out.keyMask = config_.keyMask;
  int top = 0, right = 0, bottom = 0, left = 0;
  renderer_.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  out.safe = bobolua::Rect{left, top, out.width - left - right, out.height - top - bottom};
}

void LuaGfxCanvas::clear() {
  if (open()) renderer_.clearScreen();
}

void LuaGfxCanvas::fill(const int x, const int y, const int w, const int h, const Ink ink, const int radius) {
  if (w <= 0 || h <= 0 || !open()) return;
  if (radius > 0) {
    const int r = radius * 2 > w ? w / 2 : radius * 2 > h ? h / 2 : radius;
    renderer_.fillRoundedRect(x, y, w, h, r, color(ink));
  } else if (ink == Ink::LightGray || ink == Ink::DarkGray) {
    renderer_.fillRectDither(x, y, w, h, color(ink));
  } else {
    renderer_.fillRect(x, y, w, h, black(ink));
  }
}

void LuaGfxCanvas::frame(const int x, const int y, const int w, const int h, const int lineWidth, const Ink ink,
                         const int radius) {
  if (w <= 0 || h <= 0 || !open()) return;
  if (radius > 0)
    renderer_.drawRoundedRect(x, y, w, h, lineWidth, radius * 2 > h ? h / 2 : radius, black(ink));
  else
    renderer_.drawRect(x, y, w, h, lineWidth, black(ink));
}

void LuaGfxCanvas::line(const int x1, const int y1, const int x2, const int y2, const int lineWidth, const Ink ink) {
  if (open()) renderer_.drawLine(x1, y1, x2, y2, lineWidth, black(ink));
}

void LuaGfxCanvas::veil(const int x, const int y, const int w, const int h) {
  if (w <= 0 || h <= 0 || !open()) return;
  for (int yy = y + (y & 1); yy < y + h; yy += 2)
    for (int xx = x + (x & 1); xx < x + w; xx += 2) renderer_.drawPixel(xx, yy, true);
}

void LuaGfxCanvas::bitmap(const uint8_t* bits, const int w, const int h, const int x, const int y, const Ink ink,
                          const int scale) {
  if (!bits || w <= 0 || h <= 0 || !open()) return;
  const int rowBytes = (w + 7) / 8;
  const bool ink1 = black(ink);
  for (int row = 0; row < h; ++row) {
    const uint8_t* line = bits + row * rowBytes;
    // Runs of set bits become one rectangle each.
    for (int col = 0; col < w;) {
      if (!((line[col >> 3] >> (7 - (col & 7))) & 1)) {
        ++col;
        continue;
      }
      const int start = col;
      while (col < w && ((line[col >> 3] >> (7 - (col & 7))) & 1)) ++col;
      renderer_.fillRect(x + start * scale, y + row * scale, (col - start) * scale, scale, ink1);
    }
  }
}

int LuaGfxCanvas::iconSize(const char* name) {
  const freeink::Icon* icon = findIcon(name);
  return icon ? icon->w : 0;
}

bool LuaGfxCanvas::icon(const char* name, const int x, const int y, const Ink ink) {
  const freeink::Icon* icon = findIcon(name);
  if (!icon) return false;
  if (!open()) return true;
  // Icon bits: 0 = ink, 1 = leave (freeink-sdk Icon.h), rows MSB-first.
  const int rowBytes = (icon->w + 7) / 8;
  const bool ink1 = black(ink);
  for (int row = 0; row < icon->h; ++row) {
    const uint8_t* line = icon->bits + row * rowBytes;
    for (int col = 0; col < icon->w;) {
      if ((line[col >> 3] >> (7 - (col & 7))) & 1) {
        ++col;
        continue;
      }
      const int start = col;
      while (col < icon->w && !((line[col >> 3] >> (7 - (col & 7))) & 1)) ++col;
      renderer_.fillRect(x + start, y + row, col - start, 1, ink1);
    }
  }
  return true;
}

int LuaGfxCanvas::text(const Font font, const int x, const int y, const char* utf8, const Ink ink, const bool bold) {
  if (!utf8 || !*utf8) return 0;
  if (open()) renderer_.drawText(fontId(font), x, y, utf8, black(ink), style(bold));
  return renderer_.getTextAdvanceX(fontId(font), utf8, style(bold));
}

int LuaGfxCanvas::measure(const Font font, const char* utf8, const bool bold) {
  return utf8 && *utf8 ? renderer_.getTextAdvanceX(fontId(font), utf8, style(bold)) : 0;
}

int LuaGfxCanvas::lineHeight(const Font font) { return renderer_.getLineHeight(fontId(font)); }

uint32_t LuaGfxCanvas::missingGlyph(const Font font, const char* utf8) {
  if (!utf8) return 0;
  const auto& fonts = renderer_.getFontMap();
  const auto primary = fonts.find(fontId(font));
  if (primary == fonts.end()) return 0;
  const int fallbackId = renderer_.fallbackFontFor(fontId(font));
  const auto fallback = fallbackId ? fonts.find(fallbackId) : fonts.end();
  const auto* p = reinterpret_cast<const uint8_t*>(utf8);
  uint32_t cp;
  while ((cp = utf8NextCodepoint(&p))) {
    if (cp < 0x20 || primary->second.hasCodepoint(cp)) continue;
    if (fallback != fonts.end() && fallback->second.hasCodepoint(cp)) continue;
    return cp;
  }
  return 0;
}

// The UI face is the built-in base subset of BoBo 宋体 (about 1,500 code
// points); the SD system font, when present, is chained behind it and covers
// all of CJK Unified Ideographs. A rare ideograph tells the two apart.
bool LuaGfxCanvas::systemFont() {
  const auto& fonts = renderer_.getFontMap();
  const auto body = fonts.find(UI_10_FONT_ID);
  return body != fonts.end() && body->second.hasCodepoint(0x9F98) && body->second.hasCodepoint(0x4E28);
}

}  // namespace apps::lua
