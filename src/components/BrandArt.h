#pragma once

#include <cstdint>

#include "components/themes/BaseTheme.h"

class GfxRenderer;

// The BoBo brand's art (docs/brand.md), drawn from geometry so it is exact at any
// size: the capsule (the AI key, a voice capsule) in its forms, the mascot, the
// system icons, the UI parts that take the capsule's shape, the empty-state
// glyphs and the procedural wallpapers. Black on white unless said otherwise;
// an outline clears its inside to the other colour.
namespace brand {

// Outline, solid, or the key: top half solid, bottom half an outline, a seam
// between them (vertical capsules only; a horizontal key draws as an outline).
enum class Fill : uint8_t { Outline, Solid, Key };
// A capsule filling `r`: vertical when taller than wide. `line` is the outline's width.
void capsule(const GfxRenderer& g, const Rect& r, Fill fill, int line, bool black = true);
// A capsule outline split into `segments` equal cells, `filled` of them solid from
// the bottom (vertical: the charging capsule) or the left (horizontal: progress).
void segmentedCapsule(const GfxRenderer& g, const Rect& r, int segments, int filled, int line);

// The mascot: an upright key capsule with a face, `height` tall, centred on (cx, cy).
// Its decorations (dots, arcs, the book) reach about 0.4 x height beyond the body.
enum class Pose : uint8_t { Happy, Thinking, Listening, Reading, Sleeping };
void mascot(const GfxRenderer& g, int cx, int cy, int height, Pose pose);

// A switch: a horizontal capsule; off = outline with an outlined knob on the left,
// on = solid with a white knob on the right.
void toggle(const GfxRenderer& g, const Rect& r, bool on);
// Page dots of diameter `dot` centred in `band`; the active page is a short capsule.
void pageDots(const GfxRenderer& g, const Rect& band, int count, int active, int dot);
// A solid capsule with the text in white, `height` tall; badgeWidth() is its width.
int badgeWidth(const GfxRenderer& g, int fontId, const char* text, int height);
void badge(const GfxRenderer& g, int x, int y, int height, int fontId, const char* text);
// A progress bar: a horizontal segmented capsule, percent 0..100.
void progress(const GfxRenderer& g, const Rect& r, int percent);

// Empty states: a capsule outline with a mark (offline: a slash across it; done: a
// check beside it; error: an exclamation beside it), `height` tall, centred on (cx, cy).
enum class State : uint8_t { Offline, Done, Error };
void stateGlyph(const GfxRenderer& g, int cx, int cy, int height, State state);

// System icons on a 24-unit grid, size x size at (x, y).
enum class Icon : uint8_t { Assistant, Capsule, Moment, Todo, Reading, Weather, Settings, Apps };
void icon(const GfxRenderer& g, Icon which, int x, int y, int size, bool black = true);

// Full-screen wallpapers (the sleep screen); Battery shows `batteryPercent`.
enum class Wall : uint8_t { CapsuleField, Key, Pixels, Sleeping, Battery, Count };
void wallpaper(GfxRenderer& g, Wall wall, int batteryPercent);

// BRAND:<page> on the serial console, for review: 0 the icons and UI parts, 1 the
// mascot's poses, 2.. the wallpapers. Draws into the frame; the caller shows it.
int galleryPages();
void gallery(GfxRenderer& g, int page);

}  // namespace brand
