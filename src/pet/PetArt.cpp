#include "PetArt.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>

namespace pet {

ArtRect PetArt::drawCentered(GfxRenderer* r, const Pose& pose, const float cx, const float cy, const int scale,
                             const int halo) const {
  const int edge = nativeSize() * std::max(0, scale);
  const ArtRect box{static_cast<int>(std::lround(cx - edge / 2.0f)), static_cast<int>(std::lround(cy - edge / 2.0f)),
                    edge, edge};
  if (!r || scale < 1) return box;
  if (halo > 0) r->fillRect(box.x - halo, box.y - halo, edge + 2 * halo, edge + 2 * halo, false);
  draw(*r, pose, box);
  return box;
}

const PetArt& spriteArt();  // SpriteArt.cpp: the strict 1-bit sprites

// The one place that picks the pet art. New art: implement PetArt and return it here.
// (DangoArt.cpp, S8's procedural Dango, is kept as a reference implementation.)
const PetArt& activeArt() { return spriteArt(); }

ArtLayout layoutArt(const PetArt& art, const ArtRect& bounds, const int maxScale) {
  ArtLayout out;
  const int n = art.nativeSize();
  if (n <= 0 || bounds.w <= 0 || bounds.h <= 0) return out;
  out.scale = std::max(0, std::min({maxScale, bounds.w / n, bounds.h / n}));
  const int edge = n * out.scale;
  out.rect = {bounds.x + (bounds.w - edge) / 2, bounds.y + (bounds.h - edge) / 2, edge, edge};
  return out;
}

void drawPet(GfxRenderer& r, const int cx, const int cy, const int scale, const Face face, const uint8_t level) {
  if (scale < 1) return;
  const PetArt& art = activeArt();
  const int n = art.nativeSize(), edge = n * scale;
  Pose pose;
  pose.face = face;
  pose.level = level;
  art.draw(r, pose, {cx - n / 2 * scale, cy - n / 2 * scale, edge, edge});
}

}  // namespace pet
