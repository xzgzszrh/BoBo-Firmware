#include "TimeGridUi.h"

#include <algorithm>
#include <cstdio>

#include "fontIds.h"

namespace timegrid {
namespace {
constexpr int kMinutesPerQuarter = 15;
constexpr int kDayMinutes = 24 * 60;
constexpr int kSkewQuarters = 4;

// A square of `size` centred in the cell at (x, y).
void centred(const GfxRenderer& renderer, const int x, const int y, const int size) {
  const int inset = (kCell - size) / 2;
  renderer.fillRect(x + inset, y + inset, size, size, true);
}
}  // namespace

int quarterOf(const int localMinutes, const int startHour) {
  const int sinceStart = ((localMinutes - startHour * 60) % kDayMinutes + kDayMinutes) % kDayMinutes;
  return sinceStart / kMinutesPerQuarter;
}

bool build(const planner::Heat& heat, const bool heatCurrent, const int localMinutes, Cells& out) {
  out = Cells{};
  const bool levels = heat.valid && heatCurrent && heat.slotMinutes > 0 && heat.slotCount > 0;
  out.startHour = heat.valid ? heat.startHour : 0;
  const int clock = localMinutes >= 0 ? quarterOf(localMinutes, out.startHour) : -1;
  if (!levels && clock < 0) return false;
  int snapshotNow = -1;
  if (levels) {
    // Each slot covers [i * slotMinutes, (i + 1) * slotMinutes); a quarter
    // takes the highest level of the slots overlapping it.
    const int count = std::min(heat.slotCount, planner::kHeatMaxSlots);
    for (int i = 0; i < count; ++i) {
      const int from = i * heat.slotMinutes;
      const int to = std::min(kDayMinutes, from + heat.slotMinutes);
      for (int q = from / kMinutesPerQuarter; q * kMinutesPerQuarter < to && q < kCells; ++q)
        out.level[q] = std::max(out.level[q], std::min<uint8_t>(heat.slots[i], 2));
    }
    snapshotNow = std::min(kCells - 1, heat.nowSlot * heat.slotMinutes / kMinutesPerQuarter);
  }
  if (clock < 0) {
    out.now = snapshotNow;
  } else {
    out.now = clock;
    // The clock well behind the snapshot means a new planner day began since:
    // its squares belong to yesterday. (A few minutes either way is clock skew.)
    if (snapshotNow - clock > kSkewQuarters) std::fill(std::begin(out.level), std::end(out.level), 0);
  }
  // What lies ahead has no level yet (an hourly slot also fills its later quarters).
  for (int q = out.now + 1; q < kCells; ++q) out.level[q] = 0;
  return true;
}

int height(const GfxRenderer& renderer) { return labelOffset() + renderer.getLineHeight(SMALL_FONT_ID); }

Rect draw(const GfxRenderer& renderer, const Cells& cells, const int x, const int y, const int width) {
  const int x0 = x + std::max(0, (width - gridWidth()) / 2);
  for (int i = 0; i < kCells; ++i) {
    const int cx = x0 + columnX(i / kRows);
    const int cy = y + (i % kRows) * kPitchY;
    if (i < cells.now) {
      const int level = cells.level[i];
      centred(renderer, cx, cy, level >= 2 ? kCell : level == 1 ? kActive : kIdle);
    } else if (i == cells.now) {
      renderer.drawRect(cx, cy, kCell, kCell, kNowStroke, true);
      centred(renderer, cx, cy, kNowDot);
    } else {
      centred(renderer, cx, cy, kFutureDot);
    }
  }
  // Hour labels: the day's start and every six hours, the last one right-aligned
  // under the grid's end (24, or the start hour again for a 04:00 day).
  const int ly = y + labelOffset();
  char label[4];
  for (int g = 0; g < kCols / kGroup; ++g) {
    snprintf(label, sizeof(label), "%d", (cells.startHour + g * kGroup) % 24);
    renderer.drawText(SMALL_FONT_ID, x0 + columnX(g * kGroup), ly, label);
  }
  snprintf(label, sizeof(label), "%d", cells.startHour == 0 ? 24 : cells.startHour);
  renderer.drawText(SMALL_FONT_ID, x0 + gridWidth() - renderer.getTextWidth(SMALL_FONT_ID, label), ly, label);
  return Rect{x0, y, gridWidth(), height(renderer)};
}

}  // namespace timegrid
