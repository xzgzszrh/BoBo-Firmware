#pragma once

#include <GfxRenderer.h>

#include <cstdint>

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"
#include "planner/Planner.h"

// 方格时钟, the square time grid on Today: the
// day's 96 quarter hours as 24 columns (hours) x 4 rows (quarters) from the
// planner day's start hour, in four groups of six hours like a radio scale.
// Past quarters are squares sized by activity, now is a hollow cell with a
// dot, the future is a 2 px grille dot; the boundary between squares and dots
// is the time. Hour labels sit under it.
namespace timegrid {

constexpr int kCols = 24, kRows = 4, kCells = kCols * kRows, kGroup = 6;
// Keep all 24 columns inside the panel margins. Rows can spread vertically.
constexpr int kPitchX = ui::pick(17, 24);
constexpr int kPitchY = ui::pickPx(17, 24);
constexpr int kCell = ui::pickPx(13, 19);
constexpr int kGroupGap = ui::pick(6, 9);
// Past quarters: idle / did something; deep focus fills the cell.
constexpr int kIdle = ui::pickPx(5, 7);
constexpr int kActive = ui::pickPx(9, 13);
constexpr int kNowStroke = 2;
constexpr int kNowDot = 3;
constexpr int kFutureDot = 2;

constexpr int columnX(const int col) { return col * kPitchX + (col / kGroup) * kGroupGap; }
constexpr int gridWidth() { return columnX(kCols - 1) + kCell; }
constexpr int gridHeight() { return (kRows - 1) * kPitchY + kCell; }
// Hour labels start one pitch below the top of the last row (as in the mockup).
constexpr int labelOffset() { return kRows * kPitchY; }

// The quarters to draw: level 0 idle / 1 active / 2 deep for the past, `now`
// the current quarter (everything after it is future).
struct Cells {
  uint8_t level[kCells] = {};
  int now = 0;
  int startHour = 0;
};

// Minutes since local midnight -> quarter of a planner day starting at startHour.
int quarterOf(int localMinutes, int startHour);

// Fills `out` from the cloud's heat (any slot length that divides the hour:
// the old cloud's 60-minute slots each cover four quarters) and the clock.
// heatCurrent: the snapshot is of the planner day the clock is in (a stale
// cache keeps only its start hour). localMinutes: minutes since local midnight
// from the trusted clock, -1 unknown. Past quarters the snapshot did not reach
// yet read as idle. False when there is neither a usable heat nor a clock
// (then the grid is left out).
bool build(const planner::Heat& heat, bool heatCurrent, int localMinutes, Cells& out);

// Grid plus its hour labels.
int height(const GfxRenderer& renderer);
// Draws the grid centred in [x, x + width) from y; returns the band it covers
// (the rect a partial refresh repaints).
Rect draw(const GfxRenderer& renderer, const Cells& cells, int x, int y, int width);

}  // namespace timegrid
