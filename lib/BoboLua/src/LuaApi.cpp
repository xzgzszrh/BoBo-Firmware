// The API 7 surface a light app sees: the sandboxed standard library and the
// `bobo` table (app-sdk/docs/API7.md). Bindings check types and ranges and
// call the embedding's Canvas / System; no ESP or Arduino type appears here.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "LuaInternal.h"

namespace bobolua {
namespace {

Vm::Impl& I(lua_State* L) { return *implOf(L); }

constexpr int kCoordMax = 16384;

int clampCoord(const lua_Number v) {
  if (v != v) return 0;  // NaN
  if (v > kCoordMax) return kCoordMax;
  if (v < -kCoordMax) return -kCoordMax;
  return static_cast<int>(floor(v));
}

int argInt(lua_State* L, const int idx) {
  int isnum = 0;
  const lua_Number v = lua_tonumberx(L, idx, &isnum);
  if (!isnum) luaL_typeerror(L, idx, "number");
  return clampCoord(v);
}

int optInt(lua_State* L, const int idx, const int def) { return lua_isnoneornil(L, idx) ? def : argInt(L, idx); }

// Field of the options table at idx (or nil when idx is not a table).
int field(lua_State* L, const int idx, const char* name) {
  if (!lua_istable(L, idx)) {
    lua_pushnil(L);
    return LUA_TNIL;
  }
  return lua_getfield(L, idx, name);
}

int fieldInt(lua_State* L, const int idx, const char* name, const int def) {
  field(L, idx, name);
  int v = def;
  if (!lua_isnil(L, -1)) {
    int isnum = 0;
    const lua_Number n = lua_tonumberx(L, -1, &isnum);
    if (!isnum) luaL_error(L, "option '%s' must be a number", name);
    v = clampCoord(n);
  }
  lua_pop(L, 1);
  return v;
}

bool fieldBool(lua_State* L, const int idx, const char* name, const bool def) {
  field(L, idx, name);
  const bool v = lua_isnil(L, -1) ? def : lua_toboolean(L, -1) != 0;
  lua_pop(L, 1);
  return v;
}

// A string field copied into out (empty when absent).
void fieldStr(lua_State* L, const int idx, const char* name, char* out, const size_t cap) {
  field(L, idx, name);
  size_t len = 0;
  const char* s = lua_type(L, -1) == LUA_TSTRING || lua_type(L, -1) == LUA_TNUMBER ? lua_tolstring(L, -1, &len) : "";
  snprintf(out, cap, "%s", s ? s : "");
  lua_pop(L, 1);
}

Ink toInk(lua_State* L, const int idx, const Ink def) {
  if (lua_isnoneornil(L, idx)) return def;
  if (lua_isboolean(L, idx)) return lua_toboolean(L, idx) ? Ink::Black : Ink::White;
  const char* s = luaL_checkstring(L, idx);
  if (!strcmp(s, "black")) return Ink::Black;
  if (!strcmp(s, "white")) return Ink::White;
  if (!strcmp(s, "light") || !strcmp(s, "gray1")) return Ink::LightGray;
  if (!strcmp(s, "dark") || !strcmp(s, "gray2")) return Ink::DarkGray;
  luaL_argerror(L, idx, "ink: black, white, light or dark");
  return def;
}

Ink fieldInk(lua_State* L, const int idx, const char* name, const Ink def) {
  field(L, idx, name);
  const Ink ink = toInk(L, lua_gettop(L), def);
  lua_pop(L, 1);
  return ink;
}

Font toFont(lua_State* L, const int idx, const Font def) {
  if (lua_isnoneornil(L, idx)) return def;
  const char* s = luaL_checkstring(L, idx);
  if (!strcmp(s, "small")) return Font::Small;
  if (!strcmp(s, "body")) return Font::Body;
  if (!strcmp(s, "title")) return Font::Title;
  if (!strcmp(s, "digits")) return Font::Digits;
  if (!strcmp(s, "digits_large")) return Font::DigitsLarge;
  luaL_argerror(L, idx, "font: small, body, title, digits or digits_large");
  return def;
}

Font fieldFont(lua_State* L, const int idx, const char* name, const Font def) {
  field(L, idx, name);
  const Font f = toFont(L, lua_gettop(L), def);
  lua_pop(L, 1);
  return f;
}

const char* checkText(lua_State* L, const int idx, size_t* len = nullptr) {
  size_t n = 0;
  const char* s = luaL_checklstring(L, idx, &n);
  if (n > kMaxTextBytes) luaL_argerror(L, idx, "text longer than 4096 bytes");
  if (len) *len = n;
  return s;
}

int failWith(lua_State* L, const int status) {
  lua_pushnil(L);
  lua_pushstring(L, statusName(status));
  return 2;
}

ScreenInfo screen(lua_State* L) {
  ScreenInfo si;
  I(L).canvas->info(si);
  if (si.scalePercent <= 0) si.scalePercent = 100;
  return si;
}

int px(const ScreenInfo& si, const int n) { return n * si.scalePercent / 100; }

// --- UTF-8 ---------------------------------------------------------------------

size_t u8len(const unsigned char c) {
  if (c < 0x80) return 1;
  if ((c >> 5) == 6) return 2;
  if ((c >> 4) == 14) return 3;
  if ((c >> 3) == 30) return 4;
  return 1;
}

uint32_t u8cp(const unsigned char* s, const size_t n) {
  if (n == 1) return s[0];
  if (n == 2) return ((s[0] & 0x1F) << 6) | (s[1] & 0x3F);
  if (n == 3) return ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
  return ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
}

struct Span {
  size_t start, len;
};

// Greedy wrap into at most maxLines spans (0 = unlimited, capped at 256).
// Latin words stay whole where they fit; CJK breaks between characters.
int wrapText(Canvas& c, const Font font, const bool bold, const char* text, const size_t n, const int maxW,
             Span* out, const int maxLines) {
  int count = 0;
  size_t lineStart = 0;
  int width = 0;
  size_t breakAt = 0;  // a break position after a space or CJK char (0 = none)
  int widthAtBreak = 0;
  char glyph[5];
  size_t i = 0;
  const auto emit = [&](const size_t from, size_t to) {
    while (to > from && text[to - 1] == ' ') --to;
    if (count < maxLines) out[count] = Span{from, to - from};
    ++count;
  };
  while (i < n && count < maxLines) {
    const auto* u = reinterpret_cast<const unsigned char*>(text + i);
    size_t len = u8len(*u);
    if (i + len > n) len = n - i;
    if (text[i] == '\n') {
      emit(lineStart, i);
      lineStart = i + 1;
      width = 0;
      breakAt = 0;
      i += 1;
      continue;
    }
    memcpy(glyph, text + i, len);
    glyph[len] = '\0';
    const int adv = c.measure(font, glyph, bold);
    if (width + adv > maxW && i > lineStart) {
      if (breakAt > lineStart) {
        emit(lineStart, breakAt);
        lineStart = breakAt;
        while (lineStart < n && text[lineStart] == ' ') ++lineStart;
        width -= widthAtBreak;
        if (width < 0) width = 0;
      } else {
        emit(lineStart, i);
        lineStart = i;
        width = 0;
      }
      breakAt = 0;
      if (count >= maxLines) break;
    }
    width += adv;
    const uint32_t cp = u8cp(u, len);
    if (cp == ' ' || cp >= 0x2E80) {
      breakAt = i + len;
      widthAtBreak = width;
    }
    i += len;
  }
  if (lineStart < n && count < maxLines) emit(lineStart, n);
  return count < maxLines ? count : maxLines;
}

// --- sandboxed base library -------------------------------------------------------

int l_print(lua_State* L) {
  const int n = lua_gettop(L);  // before luaL_buffinit pushes its placeholder
  luaL_Buffer b;
  luaL_buffinit(L, &b);
  for (int i = 1; i <= n; ++i) {
    if (i > 1) luaL_addchar(&b, '\t');
    luaL_tolstring(L, i, nullptr);
    luaL_addvalue(&b);
  }
  luaL_pushresult(&b);
  Vm::Impl& im = I(L);
  logf(im, "%s: %.200s", im.appId, lua_tostring(L, -1));
  return 0;
}

int l_collectgarbage(lua_State* L) {
  const char* opt = luaL_optstring(L, 1, "collect");
  if (!strcmp(opt, "count")) {
    const int kb = lua_gc(L, LUA_GCCOUNT);
    const int b = lua_gc(L, LUA_GCCOUNTB);
    lua_pushnumber(L, static_cast<lua_Number>(kb) + static_cast<lua_Number>(b) / 1024);
    return 1;
  }
  if (!strcmp(opt, "collect")) {
    lua_gc(L, LUA_GCCOLLECT);
    lua_pushinteger(L, 0);
    return 1;
  }
  if (!strcmp(opt, "step")) {
    lua_pushboolean(L, lua_gc(L, LUA_GCSTEP, static_cast<int>(luaL_optinteger(L, 2, 0))));
    return 1;
  }
  return luaL_argerror(L, 1, "collectgarbage: count, collect or step");
}

// --- bobo.* ---------------------------------------------------------------------

int l_has(lua_State* L) {
  size_t len;
  const char* cap = luaL_checklstring(L, 1, &len);
  if (strlen(cap) != len) {
    lua_pushboolean(L, false);
    return 1;
  }
  Vm::Impl& im = I(L);
  const ScreenInfo si = screen(L);
  bool yes = false;
  static const char* const kAlways[] = {"canvas", "ui", "state", "timer", "time", "random", "locale", "budget",
                                        "input.key", "input.key.long", "ui.regions"};
  for (const char* a : kAlways) yes = yes || !strcmp(cap, a);
  if (!strcmp(cap, "input.touch")) yes = si.touch;
  if (!strncmp(cap, "key.", 4)) {
    if (im.api >= 8) {
      yes = (im.sys->buttonsAvailable() & claimKeyBit(cap + 4)) != 0;
    } else {
      for (int k = 0; k < static_cast<int>(Key::Count); ++k)
        if (!strcmp(cap + 4, keyName(static_cast<Key>(k)))) yes = (si.keyMask >> k) & 1;
    }
  }
  if (!strcmp(cap, "font.cjk") || !strcmp(cap, "font.system")) yes = im.canvas->systemFont();
  if (!strcmp(cap, "buttons.bind")) yes = (im.permissions & kPermButtons) != 0;
  if (!strcmp(cap, "reader.open")) yes = (im.permissions & kPermReader) && im.sys->available("reader.open");
  if (!strcmp(cap, "playback")) yes = (im.permissions & kPermPlayback) && im.sys->available("playback");
  if (!strcmp(cap, "alarm")) yes = (im.permissions & kPermAlarm) && im.sys->available("alarm");
  if (!strcmp(cap, "haptic")) yes = (im.permissions & kPermHaptic) && im.sys->available("haptic");
  if (!strcmp(cap, "input.text")) yes = im.sys->available("input.text");
  // API 8
  if (!strcmp(cap, "api8")) yes = true;
  if (!strcmp(cap, "buttons.claim")) yes = (im.permissions & kPermButtons) && (im.sys->buttonsAvailable() & kLogicalKeyMask);
  if (!strcmp(cap, "reader.engine")) yes = (im.permissions & kPermReaderEngine) != 0;
  if (!strcmp(cap, "reading.stats")) yes = (im.permissions & kPermReadingStats) != 0;
  if (!strcmp(cap, "home.books")) yes = (im.permissions & kPermHomeBooks) != 0;
  if (!strcmp(cap, "book")) yes = im.hasBook && (im.permissions & kPermReaderEngine);
  lua_pushboolean(L, yes);
  return 1;
}

int l_screen(lua_State* L) {
  const ScreenInfo si = screen(L);
  Canvas& c = *I(L).canvas;
  lua_createtable(L, 0, 10);
  lua_pushinteger(L, si.width);
  lua_setfield(L, -2, "w");
  lua_pushinteger(L, si.height);
  lua_setfield(L, -2, "h");
  lua_pushnumber(L, si.scalePercent / 100.0);
  lua_setfield(L, -2, "scale");
  lua_pushinteger(L, si.statusBarHeight);
  lua_setfield(L, -2, "status_h");
  lua_pushboolean(L, si.touch);
  lua_setfield(L, -2, "touch");
  lua_createtable(L, 0, 4);
  lua_pushinteger(L, si.safe.x);
  lua_setfield(L, -2, "x");
  lua_pushinteger(L, si.safe.y);
  lua_setfield(L, -2, "y");
  lua_pushinteger(L, si.safe.w);
  lua_setfield(L, -2, "w");
  lua_pushinteger(L, si.safe.h);
  lua_setfield(L, -2, "h");
  lua_setfield(L, -2, "safe");
  lua_createtable(L, 4, 0);
  int n = 0;
  if (I(L).api >= 8) {
    const uint32_t keys = I(L).sys->buttonsAvailable();
    for (auto k : kLogicalKeys) {
      if (!(keys & k)) continue;
      lua_pushstring(L, claimKeyName(k));
      lua_rawseti(L, -2, ++n);
    }
  } else {
    for (int k = 0; k < static_cast<int>(Key::Count); ++k) {
      if (!((si.keyMask >> k) & 1)) continue;
      lua_pushstring(L, keyName(static_cast<Key>(k)));
      lua_rawseti(L, -2, ++n);
    }
  }
  lua_setfield(L, -2, "keys");
  lua_createtable(L, 0, 3);
  lua_pushinteger(L, c.lineHeight(Font::Small));
  lua_setfield(L, -2, "small");
  lua_pushinteger(L, c.lineHeight(Font::Body));
  lua_setfield(L, -2, "body");
  lua_pushinteger(L, c.lineHeight(Font::Title));
  lua_setfield(L, -2, "title");
  lua_pushinteger(L, c.lineHeight(Font::Digits));
  lua_setfield(L, -2, "digits");
  lua_pushinteger(L, c.lineHeight(Font::DigitsLarge));
  lua_setfield(L, -2, "digits_large");
  lua_setfield(L, -2, "line_h");
  return 1;
}

int l_locale(lua_State* L) {
  lua_pushstring(L, I(L).sys->locale());
  return 1;
}

int l_budget(lua_State* L) {
  Vm::Impl& im = I(L);
  lua_createtable(L, 0, 8);
  lua_pushinteger(L, im.limits.instructions);
  lua_setfield(L, -2, "instructions");
  lua_pushinteger(L, im.limits.wallMs);
  lua_setfield(L, -2, "ms");
  lua_pushinteger(L, im.used);
  lua_setfield(L, -2, "used");
  lua_pushinteger(L, im.sys->monotonicMs() - im.startedMs);
  lua_setfield(L, -2, "elapsed_ms");
  lua_pushinteger(L, static_cast<lua_Integer>(im.limits.heapBytes));
  lua_setfield(L, -2, "heap");
  lua_pushinteger(L, static_cast<lua_Integer>(im.heapUsed));
  lua_setfield(L, -2, "heap_used");
  lua_pushinteger(L, static_cast<lua_Integer>(im.heapPeak));
  lua_setfield(L, -2, "heap_peak");
  return 1;
}

int l_log(lua_State* L) { return l_print(L); }

int l_exit(lua_State* L) {
  Vm::Impl& im = I(L);
  im.exitRequested = true;
  im.sys->requestExit();
  return 0;
}

// --- bobo.canvas ---------------------------------------------------------------------

void clearRegions(Vm::Impl& im) { im.regionCount = 0; }

int c_clear(lua_State* L) {
  Vm::Impl& im = I(L);
  im.canvas->clear();
  clearRegions(im);
  const ScreenInfo si = screen(L);
  growDirty(im, 0, 0, si.width, si.height);
  return 0;
}

int c_fill(lua_State* L) {
  const int x = argInt(L, 1), y = argInt(L, 2), w = argInt(L, 3), h = argInt(L, 4);
  const Ink ink = toInk(L, 5, Ink::Black);
  const int radius = optInt(L, 6, 0);
  Vm::Impl& im = I(L);
  im.canvas->fill(x, y, w, h, ink, radius);
  growDirty(im, x, y, w, h);
  return 0;
}

int c_rect(lua_State* L) {
  const int x = argInt(L, 1), y = argInt(L, 2), w = argInt(L, 3), h = argInt(L, 4);
  const bool fill = fieldBool(L, 5, "fill", false);
  const Ink ink = fieldInk(L, 5, "ink", Ink::Black);
  const int radius = fieldInt(L, 5, "radius", 0);
  const int width = fieldInt(L, 5, "width", 1);
  Vm::Impl& im = I(L);
  if (fill)
    im.canvas->fill(x, y, w, h, ink, radius);
  else
    im.canvas->frame(x, y, w, h, width < 1 ? 1 : width > 16 ? 16 : width, ink, radius);
  growDirty(im, x, y, w, h);
  return 0;
}

int c_line(lua_State* L) {
  const int x1 = argInt(L, 1), y1 = argInt(L, 2), x2 = argInt(L, 3), y2 = argInt(L, 4);
  int width = fieldInt(L, 5, "width", 1);
  width = width < 1 ? 1 : width > 16 ? 16 : width;
  const Ink ink = fieldInk(L, 5, "ink", Ink::Black);
  Vm::Impl& im = I(L);
  im.canvas->line(x1, y1, x2, y2, width, ink);
  const int lx = x1 < x2 ? x1 : x2, ly = y1 < y2 ? y1 : y2;
  growDirty(im, lx - width, ly - width, abs(x2 - x1) + 2 * width + 1, abs(y2 - y1) + 2 * width + 1);
  return 0;
}

// x left (align right/center inside w when given); returns the advance.
int c_text(lua_State* L) {
  int x = argInt(L, 1);
  const int y = argInt(L, 2);
  const char* s = checkText(L, 3);
  const Font font = fieldFont(L, 4, "font", Font::Body);
  const bool bold = fieldBool(L, 4, "bold", false);
  const Ink ink = fieldInk(L, 4, "ink", Ink::Black);
  const int w = fieldInt(L, 4, "w", 0);
  char align[8];
  fieldStr(L, 4, "align", align, sizeof(align));
  Vm::Impl& im = I(L);
  Canvas& c = *im.canvas;
  const int width = c.measure(font, s, bold);
  if (w > 0 && !strcmp(align, "center")) x += (w - width) / 2;
  if (w > 0 && !strcmp(align, "right")) x += w - width;
  const int adv = c.text(font, x, y, s, ink, bold);
  growDirty(im, x, y, width > adv ? width : adv, c.lineHeight(font));
  lua_pushinteger(L, adv);
  return 1;
}

int c_measure(lua_State* L) {
  const char* s = checkText(L, 1);
  const Font font = toFont(L, 2, Font::Body);
  const bool bold = lua_toboolean(L, 3) != 0;
  Canvas& c = *I(L).canvas;
  lua_pushinteger(L, c.measure(font, s, bold));
  lua_pushinteger(L, c.lineHeight(font));
  return 2;
}

int c_lineHeight(lua_State* L) {
  lua_pushinteger(L, I(L).canvas->lineHeight(toFont(L, 1, Font::Body)));
  return 1;
}

int c_missing(lua_State* L) {
  const char* s = checkText(L, 1);
  const uint32_t cp = I(L).canvas->missingGlyph(toFont(L, 2, Font::Body), s);
  if (!cp) return 0;
  lua_pushinteger(L, cp);
  return 1;
}

int c_bitmap(lua_State* L) {
  size_t len = 0;
  const char* bits = luaL_checklstring(L, 1, &len);
  const int w = argInt(L, 2), h = argInt(L, 3), x = argInt(L, 4), y = argInt(L, 5);
  const Ink ink = fieldInk(L, 6, "ink", Ink::Black);
  int scale = fieldInt(L, 6, "scale", 1);
  if (w <= 0 || h <= 0 || w > 2048 || h > 2048) return luaL_error(L, "bitmap: size 1..2048");
  if (len < static_cast<size_t>((w + 7) / 8) * static_cast<size_t>(h)) return luaL_error(L, "bitmap: data too short");
  scale = scale < 1 ? 1 : scale > 16 ? 16 : scale;
  Vm::Impl& im = I(L);
  im.canvas->bitmap(reinterpret_cast<const uint8_t*>(bits), w, h, x, y, ink, scale);
  growDirty(im, x, y, w * scale, h * scale);
  return 0;
}

int c_icon(lua_State* L) {
  const char* name = luaL_checkstring(L, 1);
  const int x = argInt(L, 2), y = argInt(L, 3);
  const Ink ink = fieldInk(L, 4, "ink", Ink::Black);
  Vm::Impl& im = I(L);
  const int size = im.canvas->iconSize(name);
  const bool ok = size > 0 && im.canvas->icon(name, x, y, ink);
  if (ok) growDirty(im, x, y, size, size);
  lua_pushboolean(L, ok);
  return 1;
}

int c_iconSize(lua_State* L) {
  const int size = I(L).canvas->iconSize(luaL_checkstring(L, 1));
  if (size <= 0) return 0;
  lua_pushinteger(L, size);
  return 1;
}

// commit{rects = {{x, y, w, h}, ...}, mode = "fast" | "half"}; without rects
// the area drawn since the last commit.
int c_commit(lua_State* L) {
  Vm::Impl& im = I(L);
  Refresh mode = Refresh::Fast;
  Rect rects[16];
  int count = 0;
  if (lua_istable(L, 1)) {
    char m[8];
    fieldStr(L, 1, "mode", m, sizeof(m));
    if (!strcmp(m, "half")) mode = Refresh::Half;
    else if (m[0] && strcmp(m, "fast")) return luaL_error(L, "commit: mode fast or half");
    if (field(L, 1, "rects") == LUA_TTABLE) {
      const int n = static_cast<int>(lua_rawlen(L, -1));
      for (int i = 1; i <= n && count < 16; ++i) {
        lua_rawgeti(L, -1, i);
        if (lua_istable(L, -1)) {
          Rect r;
          lua_rawgeti(L, -1, 1);
          lua_rawgeti(L, -2, 2);
          lua_rawgeti(L, -3, 3);
          lua_rawgeti(L, -4, 4);
          r.x = argInt(L, -4);
          r.y = argInt(L, -3);
          r.w = argInt(L, -2);
          r.h = argInt(L, -1);
          lua_pop(L, 4);
          if (r.w > 0 && r.h > 0) rects[count++] = r;
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);
  }
  if (count == 0 && im.drew) rects[count++] = im.dirty;
  // The panel refresh is the host's time, not the app's: it does not count
  // against the callback's wall-clock budget.
  const uint32_t t0 = im.sys->monotonicMs();
  im.sys->commit(rects, count, mode);
  im.hostMs += im.sys->monotonicMs() - t0;
  im.drew = false;
  return 0;
}

int c_requestFull(lua_State* L) {
  I(L).sys->requestFullRefresh();
  return 0;
}

// --- bobo.ui ---------------------------------------------------------------------------

bool addRegion(Vm::Impl& im, const char* id, const Rect& r, const int index) {
  if (im.regionCount >= kMaxRegions || r.w <= 0 || r.h <= 0) return false;
  Region& reg = im.regions[im.regionCount++];
  reg.rect = r;
  snprintf(reg.id, sizeof(reg.id), "%s", id ? id : "");
  reg.index = index;
  return true;
}

int u_region(lua_State* L) {
  const char* id = luaL_checkstring(L, 1);
  const Rect r{argInt(L, 2), argInt(L, 3), argInt(L, 4), argInt(L, 5)};
  const int index = optInt(L, 6, 0);
  if (!addRegion(I(L), id, r, index)) return failWith(L, kLimit);
  lua_pushboolean(L, 1);
  return 1;
}

int u_clearRegions(lua_State* L) {
  clearRegions(I(L));
  return 0;
}

int u_hit(lua_State* L) {
  const int x = argInt(L, 1), y = argInt(L, 2);
  Vm::Impl& im = I(L);
  for (int i = im.regionCount - 1; i >= 0; --i) {
    const Rect& r = im.regions[i].rect;
    if (x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h) {
      lua_pushstring(L, im.regions[i].id);
      lua_pushinteger(L, im.regions[i].index);
      return 2;
    }
  }
  return 0;
}

constexpr int kMaxWrapLines = 64;

int u_wrap(lua_State* L) {
  size_t n = 0;
  const char* s = checkText(L, 1, &n);
  const int w = argInt(L, 2);
  const Font font = toFont(L, 3, Font::Body);
  const bool bold = lua_toboolean(L, 4) != 0;
  Span spans[kMaxWrapLines];
  const int count = wrapText(*I(L).canvas, font, bold, s, n, w > 1 ? w : 1, spans, kMaxWrapLines);
  lua_createtable(L, count, 0);
  for (int i = 0; i < count; ++i) {
    lua_pushlstring(L, s + spans[i].start, spans[i].len);
    lua_rawseti(L, -2, i + 1);
  }
  return 1;
}

// Draws wrapped text; returns the height used and the line count.
int drawWrapped(lua_State* L, const char* s, const size_t n, const int x, const int y, const int w, const Font font,
                const bool bold, const Ink ink, const char* align, int maxLines, const int gap) {
  Vm::Impl& im = I(L);
  Canvas& c = *im.canvas;
  if (maxLines <= 0 || maxLines > kMaxWrapLines) maxLines = kMaxWrapLines;
  Span spans[kMaxWrapLines];
  const int count = wrapText(c, font, bold, s, n, w > 1 ? w : 1, spans, maxLines);
  const int lh = c.lineHeight(font);
  char line[kMaxTextBytes / 4 + 8];
  int ty = y;
  for (int i = 0; i < count; ++i) {
    size_t len = spans[i].len < sizeof(line) - 4 ? spans[i].len : sizeof(line) - 4;
    memcpy(line, s + spans[i].start, len);
    line[len] = '\0';
    // The last allowed line ends with an ellipsis when text was left over.
    const bool cut = i == count - 1 && count == maxLines && spans[i].start + spans[i].len < n;
    if (cut) {
      while (len > 0 && c.measure(font, line, bold) + c.measure(font, "\xE2\x80\xA6", bold) > w) {
        do --len;
        while (len > 0 && (static_cast<unsigned char>(line[len]) & 0xC0) == 0x80);
        line[len] = '\0';
      }
      memcpy(line + len, "\xE2\x80\xA6", 4);
    }
    int tx = x;
    const int lw = c.measure(font, line, bold);
    if (!strcmp(align, "center")) tx += (w - lw) / 2;
    if (!strcmp(align, "right")) tx += w - lw;
    c.text(font, tx, ty, line, ink, bold);
    ty += lh + gap;
  }
  const int height = count ? ty - y - gap : 0;
  growDirty(im, x, y, w, height);
  lua_pushinteger(L, height);
  lua_pushinteger(L, count);
  return 2;
}

// ui.text{text=, x=, y=, w=, font=, bold=, ink=, align=, max_lines=, gap=}
int u_text(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  field(L, 1, "text");
  size_t n = 0;
  const char* s = lua_tolstring(L, -1, &n);
  if (!s) return luaL_error(L, "ui.text: text missing");
  if (n > kMaxTextBytes) return luaL_error(L, "ui.text: text longer than 4096 bytes");
  const int textIdx = lua_gettop(L);
  const ScreenInfo si = screen(L);
  const int x = fieldInt(L, 1, "x", si.safe.x);
  const int y = fieldInt(L, 1, "y", si.safe.y);
  const int w = fieldInt(L, 1, "w", si.safe.x + si.safe.w - x);
  char align[8];
  fieldStr(L, 1, "align", align, sizeof(align));
  const int ret = drawWrapped(L, s, n, x, y, w, fieldFont(L, 1, "font", Font::Body), fieldBool(L, 1, "bold", false),
                              fieldInk(L, 1, "ink", Ink::Black), align, fieldInt(L, 1, "max_lines", 0),
                              fieldInt(L, 1, "gap", 0));
  lua_remove(L, textIdx);
  return ret;
}

// One button: black capsule with white text when primary or selected (the
// system's action pill), bold text otherwise; no outline.
void drawButton(lua_State* L, const char* text, const Rect& r, const bool filled, const Font font) {
  Vm::Impl& im = I(L);
  Canvas& c = *im.canvas;
  if (filled) c.fill(r.x, r.y, r.w, r.h, Ink::Black, r.h / 2);
  const int tw = c.measure(font, text, true);
  const int lh = c.lineHeight(font);
  c.text(font, r.x + (r.w - tw) / 2, r.y + (r.h - lh) / 2, text, filled ? Ink::White : Ink::Black, true);
  growDirty(im, r.x, r.y, r.w, r.h);
}

// ui.button{id=, text=, x=, y=, w=, h=, primary=, selected=, font=, index=}
int u_button(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  const ScreenInfo si = screen(L);
  Canvas& c = *I(L).canvas;
  char id[kMaxIdBytes];
  char text[256];
  fieldStr(L, 1, "id", id, sizeof(id));
  fieldStr(L, 1, "text", text, sizeof(text));
  const Font font = fieldFont(L, 1, "font", Font::Body);
  const int h = fieldInt(L, 1, "h", c.lineHeight(font) + px(si, 24));
  const int w = fieldInt(L, 1, "w", c.measure(font, text, true) + px(si, 48));
  const Rect r{fieldInt(L, 1, "x", si.safe.x), fieldInt(L, 1, "y", si.safe.y), w, h};
  const bool filled = fieldBool(L, 1, "primary", false) || fieldBool(L, 1, "selected", false);
  drawButton(L, text, r, filled, font);
  if (id[0]) addRegion(I(L), id, r, fieldInt(L, 1, "index", 0));
  lua_createtable(L, 0, 4);
  lua_pushinteger(L, r.x);
  lua_setfield(L, -2, "x");
  lua_pushinteger(L, r.y);
  lua_setfield(L, -2, "y");
  lua_pushinteger(L, r.w);
  lua_setfield(L, -2, "w");
  lua_pushinteger(L, r.h);
  lua_setfield(L, -2, "h");
  return 1;
}

// ui.list{id=, x=, y=, w=, items={"a", {text=, detail=}}, selected=, first=,
// rows=, row_h=, font=}: rows without separators, the selected one inverted.
int u_list(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  const ScreenInfo si = screen(L);
  Vm::Impl& im = I(L);
  Canvas& c = *im.canvas;
  char id[kMaxIdBytes];
  fieldStr(L, 1, "id", id, sizeof(id));
  const Font font = fieldFont(L, 1, "font", Font::Body);
  const int x = fieldInt(L, 1, "x", si.safe.x);
  const int y = fieldInt(L, 1, "y", si.safe.y);
  const int w = fieldInt(L, 1, "w", si.safe.x + si.safe.w - x);
  const int rowH = fieldInt(L, 1, "row_h", c.lineHeight(font) + px(si, 28));
  const int selected = fieldInt(L, 1, "selected", 0);
  const int first = fieldInt(L, 1, "first", 1);
  if (field(L, 1, "items") != LUA_TTABLE) return luaL_error(L, "ui.list: items must be a table");
  const int itemsIdx = lua_gettop(L);
  const int total = static_cast<int>(lua_rawlen(L, itemsIdx));
  const int fit = rowH > 0 ? (si.safe.y + si.safe.h - y) / rowH : 0;
  int rows = fieldInt(L, 1, "rows", fit);
  if (rows > total - first + 1) rows = total - first + 1;
  const int pad = px(si, 16);
  const int lh = c.lineHeight(font);
  int drawn = 0;
  for (int i = 0; i < rows; ++i) {
    const int index = first + i;
    if (index < 1 || index > total) continue;
    lua_rawgeti(L, itemsIdx, index);
    const char* text = nullptr;
    const char* detail = nullptr;
    if (lua_istable(L, -1)) {
      lua_getfield(L, -1, "text");
      lua_getfield(L, -2, "detail");
      text = lua_tostring(L, -2);
      detail = lua_tostring(L, -1);
    } else {
      text = lua_tostring(L, -1);
    }
    const Rect r{x, y + i * rowH, w, rowH};
    const bool sel = index == selected;
    if (sel) c.fill(r.x, r.y, r.w, r.h, Ink::Black, 0);
    const Ink ink = sel ? Ink::White : Ink::Black;
    const int ty = r.y + (rowH - lh) / 2;
    int detailW = 0;
    if (detail) {
      detailW = c.measure(Font::Small, detail, false);
      c.text(Font::Small, r.x + r.w - pad - detailW, r.y + (rowH - c.lineHeight(Font::Small)) / 2, detail, ink, false);
      detailW += pad;
    }
    if (text) c.text(font, r.x + pad, ty, text, ink, sel);
    if (id[0]) addRegion(im, id, r, index);
    lua_settop(L, itemsIdx);
    ++drawn;
  }
  lua_pop(L, 1);
  growDirty(im, x, y, w, drawn * rowH);
  lua_pushinteger(L, drawn * rowH);
  lua_pushinteger(L, drawn);
  return 2;
}

// ui.dialog{title=, text=, buttons={{id=, text=}, ...}}: the screen behind
// veiled (still visible) and a white panel; regions are replaced by the
// dialog's buttons.
int u_dialog(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  const ScreenInfo si = screen(L);
  Vm::Impl& im = I(L);
  Canvas& c = *im.canvas;
  char title[256];
  fieldStr(L, 1, "title", title, sizeof(title));
  field(L, 1, "text");
  size_t textLen = 0;
  const char* text = lua_tolstring(L, -1, &textLen);
  const int textIdx = lua_gettop(L);
  if (textLen > kMaxTextBytes) textLen = kMaxTextBytes;
  const int margin = px(si, 32), pad = px(si, 24), gap = px(si, 16);
  const Rect panel0{si.safe.x + margin, 0, si.safe.w - 2 * margin, 0};
  const int innerW = panel0.w - 2 * pad;
  Span spans[16];
  const int lines = text ? wrapText(c, Font::Body, false, text, textLen, innerW, spans, 16) : 0;
  const int titleH = title[0] ? c.lineHeight(Font::Title) + gap : 0;
  const int bodyH = lines * c.lineHeight(Font::Body);
  const int buttonH = c.lineHeight(Font::Body) + px(si, 24);
  int buttons = 0;
  if (field(L, 1, "buttons") == LUA_TTABLE) buttons = static_cast<int>(lua_rawlen(L, -1));
  const int buttonsIdx = lua_gettop(L);
  if (buttons > 3) buttons = 3;
  const int panelH = pad + titleH + bodyH + (buttons ? gap + buttonH : 0) + pad;
  Rect panel = panel0;
  panel.h = panelH;
  panel.y = si.safe.y + (si.safe.h - panelH) / 2;
  c.veil(0, 0, si.width, si.height);
  c.fill(panel.x, panel.y, panel.w, panel.h, Ink::White, px(si, 12));
  int y = panel.y + pad;
  if (title[0]) {
    c.text(Font::Title, panel.x + pad, y, title, Ink::Black, true);
    y += titleH;
  }
  char line[kMaxTextBytes / 4 + 8];
  for (int i = 0; i < lines; ++i) {
    const size_t len = spans[i].len < sizeof(line) - 1 ? spans[i].len : sizeof(line) - 1;
    memcpy(line, text + spans[i].start, len);
    line[len] = '\0';
    c.text(Font::Body, panel.x + pad, y, line, Ink::Black, false);
    y += c.lineHeight(Font::Body);
  }
  clearRegions(im);
  if (buttons) {
    y += gap;
    const int bw = (innerW - (buttons - 1) * gap) / buttons;
    for (int i = 0; i < buttons; ++i) {
      lua_rawgeti(L, buttonsIdx, i + 1);
      char id[kMaxIdBytes], label[128];
      fieldStr(L, lua_gettop(L), "id", id, sizeof(id));
      fieldStr(L, lua_gettop(L), "text", label, sizeof(label));
      lua_pop(L, 1);
      const Rect r{panel.x + pad + i * (bw + gap), y, bw, buttonH};
      drawButton(L, label, r, i == buttons - 1, Font::Body);
      addRegion(im, id[0] ? id : "dialog", r, i + 1);
    }
  }
  lua_settop(L, textIdx - 1);
  growDirty(im, 0, 0, si.width, si.height);
  lua_createtable(L, 0, 4);
  lua_pushinteger(L, panel.x);
  lua_setfield(L, -2, "x");
  lua_pushinteger(L, panel.y);
  lua_setfield(L, -2, "y");
  lua_pushinteger(L, panel.w);
  lua_setfield(L, -2, "w");
  lua_pushinteger(L, panel.h);
  lua_setfield(L, -2, "h");
  return 1;
}

// ui.show{title=, lines={...}}: the API 7 M1 draft's whole text frame (kept so
// apps written against the draft, e.g. S5's ink-* set, run unchanged): clears,
// draws the title and the wrapped lines, commits.
int u_show(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  Vm::Impl& im = I(L);
  Canvas& c = *im.canvas;
  const ScreenInfo si = screen(L);
  c.clear();
  clearRegions(im);
  const int x = si.safe.x + px(si, 24);
  const int w = si.safe.w - 2 * px(si, 24);
  const int bottom = si.safe.y + si.safe.h - px(si, 16);
  int y = si.safe.y + si.statusBarHeight + px(si, 16);
  char title[256];
  fieldStr(L, 1, "title", title, sizeof(title));
  if (title[0]) {
    c.text(Font::Title, x, y, title, Ink::Black, true);
    y += c.lineHeight(Font::Title) + px(si, 16);
  }
  if (field(L, 1, "lines") == LUA_TTABLE) {
    const int linesIdx = lua_gettop(L);
    const int n = static_cast<int>(lua_rawlen(L, linesIdx));
    for (int i = 1; i <= n && y < bottom; ++i) {
      lua_rawgeti(L, linesIdx, i);
      size_t len = 0;
      const char* s = lua_tolstring(L, -1, &len);
      if (s && len <= kMaxTextBytes) {
        const int maxLines = (bottom - y) / (c.lineHeight(Font::Body) > 0 ? c.lineHeight(Font::Body) : 1);
        drawWrapped(L, s, len, x, y, w, Font::Body, false, Ink::Black, "left", maxLines > 0 ? maxLines : 1, 0);
        y += static_cast<int>(lua_tointeger(L, -2)) + px(si, 8);
        lua_pop(L, 2);
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);
  const Rect all{0, 0, si.width, si.height};
  const uint32_t t0 = im.sys->monotonicMs();
  im.sys->commit(&all, 1, Refresh::Fast);
  im.hostMs += im.sys->monotonicMs() - t0;
  im.drew = false;
  lua_pushboolean(L, 1);
  return 1;
}

// --- bobo.time / timer / random ----------------------------------------------------------

int t_ms(lua_State* L) {
  lua_pushinteger(L, I(L).sys->monotonicMs());
  return 1;
}

int t_now(lua_State* L) {
  int64_t utc = 0;
  if (!I(L).sys->utcSeconds(utc)) return 0;
  lua_pushinteger(L, static_cast<lua_Integer>(utc));
  return 1;
}

int t_tz(lua_State* L) {
  lua_pushinteger(L, I(L).sys->tzOffsetSeconds());
  return 1;
}

int t_after(lua_State* L) {
  const lua_Integer ms = luaL_checkinteger(L, 1);
  luaL_argcheck(L, ms >= 0 && ms <= 86400000, 1, "0..86400000 ms");
  Vm::Impl& im = I(L);
  for (auto& t : im.timers) {
    if (t.active) continue;
    t.active = true;
    t.id = im.nextTimerId++;
    t.due = im.sys->monotonicMs() + static_cast<uint32_t>(ms);
    lua_pushinteger(L, t.id);
    return 1;
  }
  return failWith(L, kLimit);
}

int t_cancel(lua_State* L) {
  const lua_Integer id = luaL_checkinteger(L, 1);
  bool found = false;
  for (auto& t : I(L).timers) {
    if (t.active && t.id == id) {
      t.active = false;
      found = true;
    }
  }
  lua_pushboolean(L, found);
  return 1;
}

int r_seed(lua_State* L) {
  lua_pushinteger(L, static_cast<lua_Integer>(I(L).sys->entropy64()));
  return 1;
}

// --- services -----------------------------------------------------------------------------

bool permitted(lua_State* L, const uint32_t bit) { return (I(L).permissions & bit) != 0; }

int a_at(lua_State* L) {
  const lua_Integer utc = luaL_checkinteger(L, 1);
  char title[96];
  fieldStr(L, 2, "title", title, sizeof(title));
  if (!permitted(L, kPermAlarm)) return failWith(L, kDenied);
  int id = 0;
  const int st = I(L).sys->alarmSchedule(utc, title, id);
  if (st < 0) return failWith(L, st);
  lua_pushinteger(L, id);
  return 1;
}

int a_cancel(lua_State* L) {
  const int id = static_cast<int>(luaL_checkinteger(L, 1));
  if (!permitted(L, kPermAlarm)) return failWith(L, kDenied);
  const int st = I(L).sys->alarmCancel(id);
  if (st < 0) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}

int h_pulse(lua_State* L) {
  const int ms = static_cast<int>(luaL_optinteger(L, 1, 30));
  luaL_argcheck(L, ms > 0 && ms <= 500, 1, "1..500 ms");
  if (!permitted(L, kPermHaptic)) return failWith(L, kDenied);
  const int st = I(L).sys->haptic(ms);
  if (st < 0) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}

// input.text{title=, initial=, max=}: opens the system keyboard; the answer
// arrives as {type="text", ok=, value=}.
int in_text(lua_State* L) {
  char title[128];
  fieldStr(L, 1, "title", title, sizeof(title));
  field(L, 1, "initial");
  size_t len = 0;
  const char* initial = lua_tolstring(L, -1, &len);
  if (len > 1024) initial = nullptr;
  const int max = fieldInt(L, 1, "max", 256);
  const int st = I(L).sys->textInput(title, initial ? initial : "", max < 1 ? 1 : max > 1024 ? 1024 : max);
  lua_pop(L, 1);
  if (st < 0) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}

bool keyFromName(const char* s, Key& out) {
  for (int k = 0; k < static_cast<int>(Key::Count); ++k) {
    if (!strcmp(s, keyName(static_cast<Key>(k)))) {
      out = static_cast<Key>(k);
      return true;
    }
  }
  return false;
}

// buttons.bind(source, gesture, action): the side keys (up / down) to a
// logical key for this app while it is in front. action nil unbinds.
int b_bind(lua_State* L) {
  const char* src = luaL_checkstring(L, 1);
  const char* gesture = luaL_checkstring(L, 2);
  const char* action = luaL_optstring(L, 3, nullptr);
  if (!permitted(L, kPermButtons)) return failWith(L, kDenied);
  if (strlen(src) != lua_rawlen(L, 1) || strlen(gesture) != lua_rawlen(L, 2) ||
      (action && strlen(action) != lua_rawlen(L, 3))) return failWith(L, kInvalid);
  Key source, target = Key::Count;
  if (!keyFromName(src, source) || (source != Key::Up && source != Key::Down)) return failWith(L, kInvalid);
  Gesture g;
  if (!strcmp(gesture, "short"))
    g = Gesture::Short;
  else if (!strcmp(gesture, "long"))
    g = Gesture::Long;
  else if (!strcmp(gesture, "double"))
    return failWith(L, kUnavailable);
  else
    return failWith(L, kInvalid);
  if (action && strcmp(action, "none") && !keyFromName(action, target)) return failWith(L, kInvalid);
  Vm::Impl& im = I(L);
  if (im.api >= 8 && target != Key::Count && !claimKeyBit(keyName(target))) return failWith(L, kInvalid);
  Binding* slot = nullptr;
  for (auto& b : im.bindings)
    if (b.used && b.source == source && b.gesture == g) slot = &b;
  if (target == Key::Count) {
    if (slot) slot->used = false;
    lua_pushboolean(L, 1);
    return 1;
  }
  if (!slot)
    for (auto& b : im.bindings)
      if (!b.used) {
        slot = &b;
        break;
      }
  if (!slot) return failWith(L, kLimit);
  *slot = Binding{source, g, target, true};
  lua_pushboolean(L, 1);
  return 1;
}

int b_unbind(lua_State* L) {
  lua_settop(L, 2);
  lua_pushnil(L);
  return b_bind(L);
}

// --- API 8: borrowed keys, the engine's book, reading time, home books -----------------------

constexpr uint8_t kGestureBits[3] = {1, 2, 4};
constexpr const char* kGestureNames[3] = {"short", "long", "double"};

void pushGestures(lua_State* L, const uint32_t bits) {
  lua_createtable(L, 3, 0);
  int n = 0;
  for (int i = 0; i < 3; ++i) {
    if (!(bits & kGestureBits[i])) continue;
    lua_pushstring(L, kGestureNames[i]);
    lua_rawseti(L, -2, ++n);
  }
}

uint32_t gestureBit(const char* name) {
  for (int i = 0; i < 3; ++i)
    if (!strcmp(name, kGestureNames[i])) return kGestureBits[i];
  return 0;
}

// Read a dense list of exact names. Do not ignore misspelled trailing/map entries
// or treat a Lua string with an embedded NUL as its valid C-string prefix.
bool claimList(lua_State* L, const char* fieldName, uint32_t (*lookup)(const char*), uint32_t& bits) {
  const int type = field(L, 1, fieldName);
  if (type != LUA_TTABLE) {
    lua_pop(L, 1);
    return type == LUA_TNIL;
  }
  bits = 0;
  const lua_Integer n = lua_rawlen(L, -1);
  lua_Integer count = 0;
  lua_pushnil(L);
  while (lua_next(L, -2)) {
    const lua_Integer index = lua_isinteger(L, -2) ? lua_tointeger(L, -2) : 0;
    size_t len = 0;
    const char* s = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &len) : nullptr;
    const uint32_t bit = s && strlen(s) == len ? lookup(s) : 0;
    if (index < 1 || index > n || !bit) {
      lua_pop(L, 3);
      return false;
    }
    bits |= bit;
    ++count;
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  return count == n;
}

// claim{keys = {"up", ...}, gestures = {"short", ...}, back_edge = "narrow"}
int b_claim(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  uint32_t keys = 0, gestures = 1;  // short only unless requested
  if (!claimList(L, "keys", claimKeyBit, keys) || !claimList(L, "gestures", gestureBit, gestures))
    return failWith(L, kInvalid);
  char edge[12];
  fieldStr(L, 1, "back_edge", edge, sizeof(edge));
  if (!strcmp(edge, "narrow")) keys |= kClaimNarrowBackEdge;
  if (!permitted(L, kPermButtons)) return failWith(L, kDenied);
  uint32_t granted = 0;
  const int st = I(L).sys->buttonsClaim(keys, gestures, granted);
  if (st < 0) return failWith(L, st);
  lua_createtable(L, 0, 2);
  lua_createtable(L, 3, 0);
  int n = 0;
  uint32_t lentGestures = 0;
  for (auto k : kLogicalKeys) {
    if (!(granted & keys & k)) continue;
    lua_pushstring(L, claimKeyName(k));
    lua_rawseti(L, -2, ++n);
    lentGestures |= I(L).sys->buttonsGestures(k) & gestures;
  }
  lua_setfield(L, -2, "keys");
  pushGestures(L, lentGestures);
  lua_setfield(L, -2, "gestures");
  return 1;
}

int b_release(lua_State* L) {
  uint32_t granted = 0;
  const int st = I(L).sys->buttonsClaim(0, 0, granted);
  if (st < 0 && st != kDenied) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}

int b_available(lua_State* L) {
  Vm::Impl& im = I(L);
  const uint32_t keys = im.sys->buttonsAvailable();
  lua_createtable(L, 0, 3);
  for (auto k : kLogicalKeys) {
    if (!(keys & k)) continue;
    pushGestures(L, im.sys->buttonsGestures(k));
    lua_setfield(L, -2, claimKeyName(k));
  }
  return 1;
}

int bk_size(lua_State* L) {
  int32_t bytes = 0;
  const int st = I(L).sys->bookSize(bytes);
  if (st < 0) return failWith(L, st);
  lua_pushinteger(L, bytes);
  return 1;
}

constexpr size_t kMaxBookRead = 64 * 1024;

int bk_read(lua_State* L) {
  const lua_Integer offset = luaL_checkinteger(L, 1);
  const lua_Integer len = luaL_checkinteger(L, 2);
  luaL_argcheck(L, offset >= 0 && offset <= 0x7FFFFFFF, 1, "offset 0..2^31-1");
  luaL_argcheck(L, len >= 0 && static_cast<size_t>(len) <= kMaxBookRead, 2, "length 0..65536");
  luaL_Buffer b;
  char* buf = luaL_buffinitsize(L, &b, static_cast<size_t>(len) + 1);
  size_t got = 0;
  const int st = I(L).sys->bookRead(static_cast<uint32_t>(offset), buf, static_cast<size_t>(len), got);
  if (st < 0) {
    luaL_pushresultsize(&b, 0);
    lua_pop(L, 1);
    return failWith(L, st);
  }
  luaL_pushresultsize(&b, got);
  return 1;
}

int bk_position(lua_State* L) {
  size_t refLen = 0;
  const char* ref = luaL_checklstring(L, 1, &refLen);
  const int progress = static_cast<int>(luaL_optinteger(L, 2, -1));
  if (refLen > 255 || progress < -1 || progress > 100) return failWith(L, kInvalid);
  if (!permitted(L, kPermReaderEngine)) return failWith(L, kDenied);
  const int st = I(L).sys->bookPosition(ref, progress);
  if (st < 0) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}

int okOr(lua_State* L, const int st) {
  if (st < 0) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}

int rs_begin(lua_State* L) {
  const char* key = luaL_checkstring(L, 1);
  const char* title = luaL_optstring(L, 2, "");
  if (!permitted(L, kPermReadingStats)) return failWith(L, kDenied);
  char cut[64];
  snprintf(cut, sizeof(cut), "%s", title);
  // Never end on half a character.
  size_t n = strlen(cut);
  if (n == sizeof(cut) - 1) {
    while (n > 0 && (static_cast<unsigned char>(cut[n - 1]) & 0xC0) == 0x80) --n;
    if (n > 0 && (static_cast<unsigned char>(cut[n - 1]) & 0xC0) == 0xC0) --n;
    cut[n] = '\0';
  }
  return okOr(L, I(L).sys->readingBegin(key, cut));
}
int rs_page(lua_State* L) {
  if (!permitted(L, kPermReadingStats)) return failWith(L, kDenied);
  return okOr(L, I(L).sys->readingPage());
}
int rs_visible(lua_State* L) {
  const bool visible = lua_toboolean(L, 1) != 0;
  if (!permitted(L, kPermReadingStats)) return failWith(L, kDenied);
  return okOr(L, I(L).sys->readingVisible(visible));
}
int rs_finish(lua_State* L) {
  if (!permitted(L, kPermReadingStats)) return failWith(L, kDenied);
  return okOr(L, I(L).sys->readingFinish());
}

// home.put{key=, title=, author=, ref=, cover=, progress=}
int hm_put(lua_State* L) {
  luaL_checktype(L, 1, LUA_TTABLE);
  char key[80], title[136], author[96], ref[272], cover[112];
  fieldStr(L, 1, "key", key, sizeof(key));
  fieldStr(L, 1, "title", title, sizeof(title));
  fieldStr(L, 1, "author", author, sizeof(author));
  fieldStr(L, 1, "ref", ref, sizeof(ref));
  fieldStr(L, 1, "cover", cover, sizeof(cover));
  const int progress = fieldInt(L, 1, "progress", -1);
  if (!permitted(L, kPermHomeBooks)) return failWith(L, kDenied);
  return okOr(L, I(L).sys->homePut(key, title, author, ref, cover, progress));
}
int hm_remove(lua_State* L) {
  const char* key = luaL_checkstring(L, 1);
  if (!permitted(L, kPermHomeBooks)) return failWith(L, kDenied);
  return okOr(L, I(L).sys->homeRemove(key));
}
int hm_clear(lua_State* L) {
  if (!permitted(L, kPermHomeBooks)) return failWith(L, kDenied);
  return okOr(L, I(L).sys->homeClear());
}

int rd_open(lua_State* L) {
  const char* ref = luaL_checkstring(L, 1);
  if (!permitted(L, kPermReader)) return failWith(L, kDenied);
  int handle = 0;
  const int st = I(L).sys->readerOpen(ref, handle);
  if (st < 0) return failWith(L, st);
  lua_pushinteger(L, handle);
  return 1;
}

int pb_play(lua_State* L) {
  if (!permitted(L, kPermPlayback)) return failWith(L, kDenied);
  const char* refs[8];
  int count = 0;
  if (lua_istable(L, 1)) {
    const int n = static_cast<int>(lua_rawlen(L, 1));
    for (int i = 1; i <= n && count < 8; ++i) {
      lua_rawgeti(L, 1, i);
      refs[count++] = luaL_checkstring(L, -1);  // anchored by the table
      lua_pop(L, 1);
    }
  } else {
    refs[count++] = luaL_checkstring(L, 1);
  }
  int handle = 0;
  const int st = I(L).sys->playbackPlay(refs, count, handle);
  if (st < 0) return failWith(L, st);
  lua_pushinteger(L, handle);
  return 1;
}

int pbControl(lua_State* L, const char* op) {
  const int handle = static_cast<int>(luaL_checkinteger(L, 1));
  if (!permitted(L, kPermPlayback)) return failWith(L, kDenied);
  const int st = I(L).sys->playbackControl(handle, op);
  if (st < 0) return failWith(L, st);
  lua_pushboolean(L, 1);
  return 1;
}
int pb_pause(lua_State* L) { return pbControl(L, "pause"); }
int pb_resume(lua_State* L) { return pbControl(L, "resume"); }
int pb_stop(lua_State* L) { return pbControl(L, "stop"); }
int pb_next(lua_State* L) { return pbControl(L, "next"); }

int pb_query(lua_State* L) {
  const int handle = static_cast<int>(luaL_checkinteger(L, 1));
  if (!permitted(L, kPermPlayback)) return failWith(L, kDenied);
  int state = 0, index = 0, count = 0;
  const int st = I(L).sys->playbackQuery(handle, state, index, count);
  if (st < 0) return failWith(L, st);
  lua_createtable(L, 0, 3);
  static const char* const kStates[] = {"stopped", "playing", "paused", "interrupted"};
  lua_pushstring(L, kStates[state >= 0 && state < 4 ? state : 0]);
  lua_setfield(L, -2, "state");
  lua_pushinteger(L, index + 1);
  lua_setfield(L, -2, "index");
  lua_pushinteger(L, count);
  lua_setfield(L, -2, "count");
  return 1;
}

void setFuncs(lua_State* L, const char* name, const luaL_Reg* fns) {
  lua_newtable(L);
  luaL_setfuncs(L, fns, 0);
  lua_setfield(L, -2, name);
}

void openLib(lua_State* L, const char* name, lua_CFunction fn) {
  luaL_requiref(L, name, fn, 1);
  lua_pop(L, 1);
}

}  // namespace

void installApi(lua_State* L) {
  openLib(L, LUA_GNAME, luaopen_base);
  openLib(L, LUA_STRLIBNAME, luaopen_string);
  openLib(L, LUA_TABLIBNAME, luaopen_table);
  openLib(L, LUA_MATHLIBNAME, luaopen_math);
  openLib(L, LUA_UTF8LIBNAME, luaopen_utf8);
  // No files, no code loading, no bytecode (API7.md §4).
  static const char* const kRemoved[] = {"dofile", "loadfile", "load", "require", "warn"};
  for (const char* name : kRemoved) {
    lua_pushnil(L);
    lua_setglobal(L, name);
  }
  lua_getglobal(L, LUA_STRLIBNAME);
  lua_pushnil(L);
  lua_setfield(L, -2, "dump");
  lua_pop(L, 1);
  lua_register(L, "print", l_print);
  lua_register(L, "collectgarbage", l_collectgarbage);
  // math.random works offline: seeded from the host's entropy, reseedable.
  lua_getglobal(L, LUA_MATHLIBNAME);
  lua_getfield(L, -1, "randomseed");
  lua_pushinteger(L, static_cast<lua_Integer>(implOf(L)->sys->entropy64()));
  lua_call(L, 1, 0);
  lua_pop(L, 1);

  static const luaL_Reg kBobo[] = {{"has", l_has},       {"screen", l_screen}, {"locale", l_locale},
                                   {"budget", l_budget}, {"log", l_log},       {"exit", l_exit},
                                   {nullptr, nullptr}};
  static const luaL_Reg kCanvas[] = {{"clear", c_clear},
                                     {"fill", c_fill},
                                     {"rect", c_rect},
                                     {"line", c_line},
                                     {"text", c_text},
                                     {"measure", c_measure},
                                     {"line_height", c_lineHeight},
                                     {"missing", c_missing},
                                     {"bitmap", c_bitmap},
                                     {"icon", c_icon},
                                     {"icon_size", c_iconSize},
                                     {"commit", c_commit},
                                     {"request_full", c_requestFull},
                                     {nullptr, nullptr}};
  static const luaL_Reg kUi[] = {{"region", u_region}, {"clear_regions", u_clearRegions},
                                 {"hit", u_hit},       {"wrap", u_wrap},
                                 {"text", u_text},     {"button", u_button},
                                 {"list", u_list},     {"dialog", u_dialog},
                                 {"show", u_show},
                                 {nullptr, nullptr}};
  static const luaL_Reg kState[] = {{"get", storeGet},
                                    {"set", storeSet},
                                    {"delete", storeDelete},
                                    {"keys", storeKeys},
                                    {nullptr, nullptr}};
  static const luaL_Reg kTime[] = {{"ms", t_ms}, {"now", t_now}, {"tz", t_tz}, {nullptr, nullptr}};
  static const luaL_Reg kTimer[] = {{"after", t_after}, {"cancel", t_cancel}, {nullptr, nullptr}};
  static const luaL_Reg kRandom[] = {{"seed", r_seed}, {nullptr, nullptr}};
  static const luaL_Reg kAlarm[] = {{"at", a_at}, {"cancel", a_cancel}, {nullptr, nullptr}};
  static const luaL_Reg kHaptic[] = {{"pulse", h_pulse}, {nullptr, nullptr}};
  static const luaL_Reg kButtons[] = {{"bind", b_bind},       {"unbind", b_unbind},
                                      {"claim", b_claim},     {"release", b_release},
                                      {"available", b_available}, {nullptr, nullptr}};
  static const luaL_Reg kBook[] = {{"size", bk_size}, {"read", bk_read}, {"position", bk_position}, {nullptr, nullptr}};
  static const luaL_Reg kReading[] = {{"begin", rs_begin},
                                      {"page", rs_page},
                                      {"visible", rs_visible},
                                      {"finish", rs_finish},
                                      {nullptr, nullptr}};
  static const luaL_Reg kHome[] = {{"put", hm_put}, {"remove", hm_remove}, {"clear", hm_clear}, {nullptr, nullptr}};
  static const luaL_Reg kReader[] = {{"open", rd_open}, {nullptr, nullptr}};
  static const luaL_Reg kInput[] = {{"text", in_text}, {nullptr, nullptr}};
  static const luaL_Reg kPlayback[] = {{"play", pb_play},     {"pause", pb_pause}, {"resume", pb_resume},
                                       {"stop", pb_stop},     {"next", pb_next},   {"query", pb_query},
                                       {nullptr, nullptr}};

  lua_newtable(L);
  luaL_setfuncs(L, kBobo, 0);
  lua_pushinteger(L, kApiLevel);
  lua_setfield(L, -2, "api");
  lua_pushstring(L, LUA_RELEASE);
  lua_setfield(L, -2, "lua");
  setFuncs(L, "canvas", kCanvas);
  setFuncs(L, "ui", kUi);
  setFuncs(L, "state", kState);
  setFuncs(L, "time", kTime);
  setFuncs(L, "clock", kTime);  // API7 M1 draft name (bobo.clock.ms)
  setFuncs(L, "timer", kTimer);
  setFuncs(L, "random", kRandom);
  setFuncs(L, "alarm", kAlarm);
  setFuncs(L, "haptic", kHaptic);
  setFuncs(L, "buttons", kButtons);
  setFuncs(L, "reader", kReader);
  setFuncs(L, "input", kInput);
  setFuncs(L, "playback", kPlayback);
  setFuncs(L, "book", kBook);
  setFuncs(L, "reading", kReading);
  setFuncs(L, "home", kHome);
  lua_setglobal(L, "bobo");
}

}  // namespace bobolua
