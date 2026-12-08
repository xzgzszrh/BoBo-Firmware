#pragma once

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdint>

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

// Where the AI key sits on the bezel, in physical panel pixels: the panel's
// native frame, the one touch reports before GfxRenderer::tapToLogical(). The
// key sits on the upper part of the portrait screen's right edge (the panel's
// top edge, about 30% along it); not precisely measured.
inline constexpr int kAiKeyPhysicalX = ui::pick(240, 365);
inline constexpr int kAiKeyPhysicalY = 0;

// The screen edge nearest the AI key in the live orientation and the key's
// logical position along it (y on Left/Right, x on Top/Bottom).
struct AiKeyAnchor {
  enum class Edge : uint8_t { Left, Right, Top, Bottom };
  Edge edge;
  int along;
};

namespace aikey {

// A physical panel pixel in logical screen coordinates, the transform of
// GfxRenderer::tapToLogical().
inline void physicalToLogical(const GfxRenderer& renderer, int physX, int physY, int& x, int& y) {
  const int panelW = renderer.getDisplayWidth();
  const int panelH = renderer.getDisplayHeight();
  physX = std::clamp(physX, 0, panelW - 1);
  physY = std::clamp(physY, 0, panelH - 1);
  switch (renderer.getOrientation()) {
    case GfxRenderer::Portrait:
      x = panelH - 1 - physY;
      y = physX;
      break;
    case GfxRenderer::PortraitInverted:
      x = physY;
      y = panelW - 1 - physX;
      break;
    case GfxRenderer::LandscapeClockwise:
      x = panelW - 1 - physX;
      y = panelH - 1 - physY;
      break;
    case GfxRenderer::LandscapeCounterClockwise:
    default:
      x = physX;
      y = physY;
      break;
  }
}

}  // namespace aikey

inline AiKeyAnchor aiKeyAnchor(const GfxRenderer& renderer) {
  int x = 0;
  int y = 0;
  aikey::physicalToLogical(renderer, kAiKeyPhysicalX, kAiKeyPhysicalY, x, y);
  const int right = renderer.getScreenWidth() - 1 - x;
  const int bottom = renderer.getScreenHeight() - 1 - y;
  const int nearest = std::min({x, right, y, bottom});
  if (nearest == right) return {AiKeyAnchor::Edge::Right, y};
  if (nearest == x) return {AiKeyAnchor::Edge::Left, y};
  if (nearest == y) return {AiKeyAnchor::Edge::Top, x};
  return {AiKeyAnchor::Edge::Bottom, x};
}

// The recording bubble: a black horizontal capsule at the key's edge with a
// fixed white voice-wave silhouette. It only ever grows (each frame covers the
// last one), from the edge inward on Left/Right, both ways along Top/Bottom.
namespace aikey {

inline constexpr int kBubbleHeight = ui::pick(40, 52);
inline constexpr int kBubbleMinLength = ui::pick(64, 80);
inline constexpr int kBubbleMaxPercent = 60;  // of the viewable width
inline constexpr int kEdgeGap = ui::pick(8, 10);
// White ring that separates the bubble from dark content under it.
inline constexpr int kHalo = ui::pick(2, 3);
inline constexpr int kBarWidth = ui::pick(4, 5);
inline constexpr int kBarPitch = ui::pick(9, 11);
inline constexpr int kBarInsetY = ui::pick(9, 12);
inline constexpr uint32_t kGrowMs = 60000;
// Ease-out: half of the growth by this point, so a few seconds of speech
// visibly lengthen the bubble; it then slows and is full at kGrowMs.
inline constexpr uint32_t kGrowHalfMs = 5000;
// Bar heights in percent of the bar band, repeated along the bubble.
inline constexpr uint8_t kWave[] = {40, 70, 100, 55, 85, 35, 65, 95, 50, 75, 30, 60, 90, 45};
inline constexpr int kWaveCount = static_cast<int>(sizeof(kWave) / sizeof(kWave[0]));

inline bool alongSide(const AiKeyAnchor::Edge edge) {
  return edge == AiKeyAnchor::Edge::Left || edge == AiKeyAnchor::Edge::Right;
}

// Viewable area in logical coordinates: [left, right) x [top, bottom).
struct Bounds {
  int left, top, right, bottom;
};

inline Bounds viewable(const GfxRenderer& renderer) {
  int top = 0;
  int right = 0;
  int bottom = 0;
  int left = 0;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  return {left, top, renderer.getScreenWidth() - right, renderer.getScreenHeight() - bottom};
}

// Grows with the speaking time (fast first, then slower; see kGrowHalfMs) to
// ~60% of the viewable width at kGrowMs, in whole bar steps (two on
// Top/Bottom, one per side).
inline int bubbleLength(const GfxRenderer& renderer, const AiKeyAnchor& anchor, const uint32_t elapsedMs) {
  const Bounds v = viewable(renderer);
  const int usable = v.right - v.left - 2 * kEdgeGap;
  const int longest = std::max(kBubbleMinLength, usable * kBubbleMaxPercent / 100);
  const int step = alongSide(anchor.edge) ? kBarPitch : 2 * kBarPitch;
  const uint32_t t = std::min(elapsedMs, kGrowMs);
  // f(t) = t (G + T) / (G (t + T)) with T chosen so that f(kGrowHalfMs) = 1/2: 0 at 0, 1 at G, concave.
  constexpr int64_t G = kGrowMs;
  constexpr int64_t T = static_cast<int64_t>(kGrowHalfMs) * kGrowMs / (kGrowMs - 2 * kGrowHalfMs);
  const int grown = static_cast<int>(static_cast<int64_t>(longest - kBubbleMinLength) * t * (G + T) / (G * (t + T)));
  return kBubbleMinLength + grown / step * step;
}

inline Rect bubbleRect(const GfxRenderer& renderer, const AiKeyAnchor& anchor, const uint32_t elapsedMs) {
  const Bounds v = viewable(renderer);
  const int length = bubbleLength(renderer, anchor, elapsedMs);
  if (alongSide(anchor.edge)) {
    const int y = std::clamp(anchor.along - kBubbleHeight / 2, v.top + kEdgeGap, v.bottom - kEdgeGap - kBubbleHeight);
    const int x = anchor.edge == AiKeyAnchor::Edge::Left ? v.left + kEdgeGap : v.right - kEdgeGap - length;
    return Rect{x, y, length, kBubbleHeight};
  }
  const int x = std::clamp(anchor.along - length / 2, v.left + kEdgeGap, v.right - kEdgeGap - length);
  const int y = anchor.edge == AiKeyAnchor::Edge::Top ? v.top + kEdgeGap : v.bottom - kEdgeGap - kBubbleHeight;
  return Rect{x, y, length, kBubbleHeight};
}

// The index-th wave bar of a bubble; false past the last. A bar keeps its place
// and height while the bubble grows: bars run inward from the key's edge, or
// outward from the middle on Top/Bottom.
inline bool bubbleBar(const Rect& bubble, const AiKeyAnchor::Edge edge, const int index, Rect& bar) {
  const int inset = bubble.height / 2;  // clear of the round ends
  if (index < 0) return false;
  int x = 0;
  int wave = 0;
  if (alongSide(edge)) {
    const int room = bubble.width - 2 * inset - kBarWidth;
    if (room < 0 || index > room / kBarPitch) return false;
    x = edge == AiKeyAnchor::Edge::Left ? bubble.x + inset + index * kBarPitch
                                        : bubble.x + bubble.width - inset - kBarWidth - index * kBarPitch;
    wave = index;
  } else {
    // A centre bar, then pairs of bars around it.
    const int room = bubble.width / 2 - inset - (kBarWidth - kBarWidth / 2);
    const int ring = (index + 1) / 2;
    if (room < 0 || ring > room / kBarPitch) return false;
    x = bubble.x + bubble.width / 2 - kBarWidth / 2 + (index % 2 ? ring : -ring) * kBarPitch;
    wave = ring;
  }
  const int band = bubble.height - 2 * kBarInsetY;
  const int height = std::max(kBarWidth, band * kWave[wave % kWaveCount] / 100);
  bar = Rect{x, bubble.y + (bubble.height - height) / 2, kBarWidth, height};
  return true;
}

}  // namespace aikey
