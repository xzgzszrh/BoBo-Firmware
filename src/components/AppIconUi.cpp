#include "AppIconUi.h"

#include <bobo/storage.h>

#include <algorithm>
#include <cstring>

#include "components/BraunKeys.h"
#include "components/icons/appIcons.h"
#include "components/icons/boboReadIcon.h"
#include "components/icons/huabaoIcon.h"
#include "components/icons/momentsIcon.h"
#include "components/icons/pomodoroIcon.h"
#include "components/icons/readingStatsIcon.h"
#include "components/icons/weatherIcon.h"
#include "fontIds.h"

namespace appicon {
namespace {
constexpr size_t kIconFileCap = 1024;
constexpr size_t kHeaderBytes = 12;
}  // namespace

const freeink::Icon* builtinGlyph(const apps::Builtin kind) {
  switch (kind) {
    case apps::Builtin::WeRead:
      return &icon_app_weread;
    case apps::Builtin::Store:
      return &icon_app_store;
    case apps::Builtin::Assistant:
      return &icon_app_assistant;
    case apps::Builtin::Transfer:
      return &icon_app_transfer;
    case apps::Builtin::Journal:
      return &icon_app_journal;
    case apps::Builtin::Memory:
      return &icon_app_memory;
    case apps::Builtin::Capsules:
      return &icon_app_inbox;
    case apps::Builtin::Pomodoro:
      return &icon_app_pomodoro;
    case apps::Builtin::Weather:
      return &icon_app_weather;
    case apps::Builtin::Huabao:
      return &icon_app_huabao;
    case apps::Builtin::BoBoRead:
      return &icon_app_boboread;
    case apps::Builtin::Moments:
      return &icon_app_moments;
    case apps::Builtin::ReadingStats:
      return &icon_app_readingstats;
    case apps::Builtin::None:
      break;
  }
  return nullptr;
}

void firstChar(const char* text, char (&out)[8]) {
  size_t len = 1;
  const auto lead = static_cast<uint8_t>(text[0]);
  if (lead >= 0xF0)
    len = 4;
  else if (lead >= 0xE0)
    len = 3;
  else if (lead >= 0xC0)
    len = 2;
  len = std::min(len, strnlen(text, 4));
  memcpy(out, text, len);
  out[len] = '\0';
}

bool loadIcon(const std::string& id, const int maxPx, Bitmap& out) {
  return loadIconFile(apps::appFile(id, "icon.bin"), maxPx, out);
}

bool loadIconFile(const std::string& path, const int maxPx, Bitmap& out) {
  out = {};
  std::string data;
  if (!bobo::storage::readFileToString("APPS", path, kIconFileCap, data)) return false;
  if (data.size() < kHeaderBytes || data.compare(0, 8, "BOBOICN1") != 0) return false;
  const auto* p = reinterpret_cast<const uint8_t*>(data.data());
  const uint16_t w = p[8] | p[9] << 8;
  const uint16_t h = p[10] | p[11] << 8;
  if (!w || !h || w > maxPx || h > maxPx || data.size() < kHeaderBytes + static_cast<size_t>((w + 7) / 8) * h)
    return false;
  out.w = w;
  out.h = h;
  out.bits.assign(data.begin() + kHeaderBytes, data.end());
  return true;
}

int drawKey(const GfxRenderer& renderer, const apps::AppInfo& app, const Bitmap* icon, const int cx, const int cy,
            const int d, const int labelWidth, const bool focused) {
  ui::keys::Face face;
  char letter[8];
  if (const freeink::Icon* glyph = builtinGlyph(app.builtin)) {
    face.icon = glyph;
  } else if (icon && !icon->bits.empty()) {
    face.bits = icon->bits.data();
    face.bitsW = icon->w;
    face.bitsH = icon->h;
  } else {
    firstChar(app.label(), letter);
    face.text = letter;
    face.textFont = UI_12_FONT_ID;
  }
  return ui::keys::roundKey(renderer, cx, cy, d, face, app.label(), labelWidth, focused);
}

void drawDisc(const GfxRenderer& renderer, const char* name, const freeink::Icon* glyph, const Bitmap* icon,
              const int cx, const int cy, const int d, const bool focused, const int letterFont) {
  ui::keys::Face face;
  char letter[8];
  if (glyph) {
    face.icon = glyph;
  } else if (icon && !icon->bits.empty()) {
    face.bits = icon->bits.data();
    face.bitsW = icon->w;
    face.bitsH = icon->h;
  } else {
    firstChar(name && *name ? name : "?", letter);
    face.text = letter;
    face.textFont = letterFont ? letterFont : UI_12_FONT_ID;
  }
  ui::keys::roundKey(renderer, cx, cy, d, face, focused);
}

}  // namespace appicon
