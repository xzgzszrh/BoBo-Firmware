#pragma once

#include "weather/Weather.h"

class GfxRenderer;

// Weather glyphs drawn with primitives (circles, lines, a polygon), black on
// white, Lucide-like strokes: sun, moon, cloud, sun/moon behind a cloud, fog
// lines, drizzle dots, rain strokes, snowflakes, sleet and a lightning bolt.
// Any size works; the stroke follows it (2 px at the list size, ~6 px at the
// large one). Covers the square (x, y, size, size); whatever lay inside it is
// overdrawn where the cloud sits.
namespace ui::weathericon {

void draw(const GfxRenderer& renderer, weather::Icon icon, int x, int y, int size);

}  // namespace ui::weathericon
