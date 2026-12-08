#include "AvatarUi.h"

#include <GfxRenderer.h>
#include "network/BoBoCloudOrigin.h"

#include <algorithm>
#include <cmath>

#include "activities/weread/WeReadCoverUi.h"
#include "components/UiChrome.h"
#include "network/BoBoCloud.h"

namespace avatar {
namespace {

// Half-width of a disc of radius r at vertical distance dy from its center.
int halfSpan(const float r, const float dy) {
  const float q = r * r - dy * dy;
  return q > 0 ? static_cast<int>(std::sqrt(q)) : -1;
}

}  // namespace

void drawDefault(const GfxRenderer& renderer, const int x, const int y, const int d) {
  if (d <= 0) return;
  // 1 bit, no fake gray: outlines only, in the
  // proportions of the v2 mockup's 60 px avatar (me()): the ring, a head ring
  // r 9 centred 8 px above the middle, the shoulders the top half of an
  // elliptical ring 32 x 28 px whose centre line is 20 px below the middle.
  namespace chrome = ui::chrome;
  constexpr int stroke = chrome::kStroke;
  chrome::strokeCircle(renderer, x, y, d, stroke);
  int head = d * 3 / 10;
  if ((d - head) % 2) ++head;  // the parity of d, so it centres
  const int headCy = y + d * 11 / 30;
  chrome::strokeCircle(renderer, x + (d - head) / 2, headCy - head / 2, head, stroke);
  const float cx = x + d / 2.0f;
  const float cy = y + d * 5 / 6.0f;
  const float rx = d * 0.267f, ry = d * 0.233f;
  const float irx = rx - stroke, iry = ry - stroke;
  for (int py = static_cast<int>(cy - ry) - 1; py < static_cast<int>(cy); ++py) {
    const float dy = py + 0.5f - cy;
    if (dy > 0) break;
    for (int px = static_cast<int>(cx - rx) - 1; px <= static_cast<int>(cx + rx) + 1; ++px) {
      const float dx = px + 0.5f - cx;
      const float outer = (dx * dx) / (rx * rx) + (dy * dy) / (ry * ry);
      const float inner = (dx * dx) / (irx * irx) + (dy * dy) / (iry * iry);
      if (outer <= 1.0f && inner > 1.0f) renderer.drawPixel(px, py, true);
    }
  }
}

void draw(const GfxRenderer& renderer, const int x, const int y, const int d) {
  const auto bobo = bobocloud::status();
  if (!bobo.bound || !WeReadCoverUi::drawCachedCover(renderer, bobocloud::origin::avatarCacheDir(), Rect{x, y, d, d})) {
    drawDefault(renderer, x, y, d);
    return;
  }
  // Round the square picture off: paper outside the disc, then the outline.
  const float r = d / 2.0f;
  for (int row = 0; row < d; ++row) {
    const int half = halfSpan(r, row + 0.5f - r);
    const int inset = half < 0 ? d / 2 : std::max(0, static_cast<int>(r) - half);
    if (inset) {
      renderer.fillRect(x, y + row, inset, 1, false);
      renderer.fillRect(x + d - inset, y + row, inset, 1, false);
    }
  }
  ui::chrome::strokeCircle(renderer, x, y, d, ui::chrome::kHairline);
}

}  // namespace avatar
