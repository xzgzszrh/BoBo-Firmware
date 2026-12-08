#include "ControlCenterUi.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "activities/MainTab.h"
#include "components/BraunKeys.h"
#include "components/UITheme.h"
#include "components/icons/controlCenterIcons.h"
#include "fontIds.h"

namespace ui::cc {

namespace {

// --- Spec (the design mockup's spec, v5 to v7) ----
constexpr int kMargin = pick(24, 30);
constexpr int kLine = pick(2, 3);  // outline width of tiles, rings, track and notice
constexpr int kGap = pick(12, 16);  // gutter between the two tiles (on the centre line)
// Status strip (the device's own: clock, battery), then the header row.
constexpr int kStripBottom = pick(10, 12) + pick(20, 26);
constexpr int kHeaderTopGap = pick(6, 8);
constexpr int kHeaderH = pick(44, 52);
constexpr int kHeaderSlot = pick(44, 52);
// Wide tiles.
constexpr int kWideTopGap = pick(6, 8);
constexpr int kWideH = pick(76, 96);
constexpr int kWideR = pick(18, 24);
constexpr int kWidePad = pick(14, 18);
constexpr int kWideDisc = pick(46, 60);
constexpr int kWideTextGap = pick(10, 14);
// Round keys: the outer discs pulled in from the margins, the middle one on the centre line.
constexpr int kRoundTopGap = pick(14, 20);
constexpr int kRoundD = pick(60, 80);
constexpr int kRoundInset = pick(8, 10);
constexpr int kKeyPad = pick(6, 8);  // a key's touch cell reaches this far above and below its disc
// Sliders: an icon disc on the left margin (black; a ring while the lamp is off or the sound muted), an
// outlined track to the right margin filled from the left, a level bar just past the fill. No container,
// no percentage.
constexpr int kSlidersTopGap = pick(16, 22);
constexpr int kSliderH = pick(48, 60);
constexpr int kSliderGap = pick(8, 10);
constexpr int kSliderDisc = pick(40, 52);
constexpr int kTrackGap = pick(12, 16);
constexpr int kTrackH = pick(30, 40);
constexpr int kTrackR = pick(10, 14);
constexpr int kLevelBar = pick(3, 4);
constexpr int kLevelGap = pick(3, 4);
constexpr int kLevelOver = pick(4, 6);
// Dead band at each end of a track, so 0 and 100 are reachable without the edge pixel.
constexpr int kSliderEndZone = pick(10, 12);
// Now-playing card.
constexpr int kCardTopGap = pick(18, 24);
constexpr int kCardR = pick(20, 28);
constexpr int kCardPad = pick(18, 24);
constexpr int kArt = pick(64, 96);
constexpr int kArtR = pick(10, 14);
constexpr int kChipH = pick(26, 34);
constexpr int kChipToArt = pick(12, 16);
constexpr int kArtToText = pick(14, 20);
constexpr int kTitleGap = pick(4, 6);
constexpr int kArtToProgress = pick(14, 20);
constexpr int kProgressH = pick(4, 6);
constexpr int kProgressTrack = 2;
constexpr int kKnob = pick(12, 16);
constexpr int kTimeGap = pick(4, 6);
constexpr int kTimeToControls = pick(6, 10);
constexpr int kPlayD = pick(56, 76);
constexpr int kCtrlPitch = pick(110, 150);
constexpr int kChipLead = pick(10, 14);
constexpr int kChipIconGap = pick(6, 8);
constexpr int kChipTrail = pick(12, 16);
constexpr int kChipBorder = pick(1, 2);
constexpr int kSourceGap = pick(6, 8);
// Notice line.
constexpr int kNoticeTopGap = pick(16, 20);
constexpr int kNoticeH = pick(40, 48);
constexpr int kNoticeInset = pick(14, 18);
constexpr int kNoticeIconGap = pick(8, 10);
constexpr int kNoticeTextGap = pick(8, 8);
// Below the lowest module, then the edge and the grabber.
constexpr int kBottomPad = pick(32, 40);
constexpr int kGrabW = pick(48, 60);
constexpr int kGrabH = pick(5, 6);
constexpr int kGrabFromBottom = pick(16, 20);
// Raised (3D) controls: white shapes on the white sheet; light falls from above, so each casts a soft shadow that
// starts at its edge with kShadowPeak / 16 ink, fades out kShadowSpread px away and sits kShadowDrop px lower (the
// higher the drop, the higher the control stands). The sheet itself casts one onto the page under its edge.
constexpr int kShadowSpread = pick(9, 13);
constexpr int kShadowDrop = pick(5, 7);
constexpr int kShadowPeak = 7;
constexpr int kEdgeShadow = pick(12, 16);
constexpr int kEdgeShadowPeak = 9;

// Ordered-dither thresholds (4 x 4 Bayer, 0..15): a level of n / 16 inks n cells of every 16.
constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// A soft shadow under the rounded rect `s` (corner radius `radius`): the rect kShadowDrop px lower, its ink
// density kShadowPeak / 16 inside and fading (quadratically) to none kShadowSpread px outside. Ink only: what is
// under it shows through the gaps.
void softShadow(const GfxRenderer& r, const Rect& s, const int radius) {
  if (s.width <= 0 || s.height <= 0) return;
  const float hx = s.width / 2.0f, hy = s.height / 2.0f;
  const float rr = static_cast<float>(std::min(radius, std::min(s.width, s.height) / 2));
  const float cx = s.x + hx, cy = s.y + hy + kShadowDrop;
  const int y0 = s.y + kShadowDrop - kShadowSpread, y1 = s.y + s.height + kShadowDrop + kShadowSpread;
  const int x0 = s.x - kShadowSpread, x1 = s.x + s.width + kShadowSpread;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      // Signed distance to the rounded rect (negative inside).
      const float qx = std::fabs(x + 0.5f - cx) - (hx - rr), qy = std::fabs(y + 0.5f - cy) - (hy - rr);
      const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
      const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rr;
      if (d >= kShadowSpread) continue;
      const float t = d <= 0 ? 1.0f : 1.0f - d / kShadowSpread;
      const int level = static_cast<int>(kShadowPeak * t * t + 0.5f);
      if (level > kBayer[y & 3][x & 3]) r.drawPixel(x, y, true);
    }
  }
}

Rect discRect(const int cx, const int cy, const int d) { return Rect{cx - d / 2, cy - d / 2, d, d}; }

// The card's height: chip row, art, progress and times, the transport row.
int cardHeight(const GfxRenderer& renderer) {
  return kCardPad + kChipH + kChipToArt + kArt + kArtToProgress + kProgressH + kTimeGap +
         renderer.getLineHeight(SMALL_FONT_ID) + kTimeToControls + kPlayD + kCardPad;
}

void fillRounded(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int radius,
                 const bool black) {
  if (w <= 0 || h <= 0) return;
  r.fillRoundedRect(x, y, w, h, radius, black ? Color::Black : Color::White);
}

// Outline of width t: the shape in black, its inside (inset t, radius - t) in white.
void outlined(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int radius,
              const int t) {
  fillRounded(r, x, y, w, h, radius, true);
  fillRounded(r, x + t, y + t, w - 2 * t, h - 2 * t, std::max(1, radius - t), false);
}

void disc(const GfxRenderer& r, const int cx, const int cy, const int d, const bool black) {
  fillRounded(r, cx - d / 2, cy - d / 2, d, d, d / 2, black);
}

void ring(const GfxRenderer& r, const int cx, const int cy, const int d, const int t) {
  disc(r, cx, cy, d, true);
  disc(r, cx, cy, d - 2 * t, false);
}

// Icon centred in a slot (C division, as the mockup's icon_in_slot).
void iconIn(const GfxRenderer& r, const freeink::Icon& icon, const int sx, const int sy, const int sw, const int sh,
            const bool black) {
  ui::keys::drawBits(r, icon.bits, icon.w, icon.h, sx + (sw - icon.w) / 2, sy + (sh - icon.h) / 2, black);
}

// One past the rightmost ink column of an icon (0 when blank).
int inkRight(const freeink::Icon& icon) {
  const int rowBytes = (icon.w + 7) / 8;
  for (int x = icon.w - 1; x >= 0; --x)
    for (int y = 0; y < icon.h; ++y)
      if (!((icon.bits[y * rowBytes + (x >> 3)] >> (7 - (x & 7))) & 1)) return x + 1;
  return 0;
}

void text(const GfxRenderer& r, const int font, const int x, const int y, const char* s, const int maxWidth,
          const bool black) {
  if (!s || !*s || maxWidth <= 0) return;
  const std::string fitted = r.truncatedText(font, s, maxWidth);
  r.drawText(font, x, y, fitted.c_str(), black);
}

const freeink::Icon& keyIcon(const Key key) {
  switch (key) {
    case Key::Saver:
      return icon_cc_r_saver;
    case Key::Night:
      return icon_cc_r_night;
    case Key::Touch:
      return icon_cc_r_touch;
    case Key::Rotate:
      return icon_cc_r_rotate;
    default:
      return icon_cc_q_refresh;
  }
}

const freeink::Icon& sliderIcon(const Slider slider, const bool headset, const bool on) {
  switch (slider) {
    case Slider::Brightness:
      return icon_cc_brightness;
    case Slider::Warmth:
      return icon_cc_warmth;
    default:
      if (!on) return icon_cc_speaker_off;  // muted
      return headset ? icon_cc_headphones : icon_cc_speaker;
  }
}

bool hasCard(const Model& m) { return m.np && m.np->state != nowplaying::State::None; }

// "m:ss" (or "h:mm:ss").
void clockText(char* out, const size_t size, const uint32_t ms) {
  const unsigned s = ms / 1000;
  if (s >= 3600)
    snprintf(out, size, "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
  else
    snprintf(out, size, "%u:%02u", s / 60, s % 60);
}

// Column geometry: the tiles, keys and sliders go in column A; the card and the notice follow them in
// portrait and stand in column B (from the tiles' top) in landscape.
struct Columns {
  int ax = 0, aw = 0;
  int bx = 0, bw = 0;
};

Columns columns(const int w, const bool split) {
  Columns c;
  const int cw = w - 2 * kMargin;
  if (!split) {
    c.ax = c.bx = kMargin;
    c.aw = c.bw = cw;
    return c;
  }
  c.aw = c.bw = (cw - kGap) / 2;
  c.ax = kMargin;
  c.bx = w - kMargin - c.bw;
  return c;
}

void drawTile(const GfxRenderer& r, const Model& m, const Tile& tile, const Rect& rect) {
  if (rect.width <= 0) return;
  if (m.raised)
    fillRounded(r, rect.x, rect.y, rect.width, rect.height, kWideR, false);  // raised: its shadow is under it
  else
    outlined(r, rect.x, rect.y, rect.width, rect.height, kWideR, kLine);
  const int cx = rect.x + kWidePad + kWideDisc / 2;
  const int cy = rect.y + rect.height / 2;
  if (tile.on)
    disc(r, cx, cy, kWideDisc, true);
  else if (!m.raised)
    ring(r, cx, cy, kWideDisc, kLine);
  const bool ink = !tile.on;
  const int sx = cx - kWideDisc / 2, sy = cy - kWideDisc / 2;
  switch (tile.glyph) {
    case TileGlyph::Cellular:
      if (m.cellGlyph) {
        const int scale = pick(1, 2);
        m.cellGlyph(r, cx - m.cellGlyphW * scale / 2, cy - m.cellGlyphH * scale / 2, scale, ink);
      }
      break;
    case TileGlyph::WifiOff:
      iconIn(r, icon_cc_w_wifi_off, sx, sy, kWideDisc, kWideDisc, ink);
      break;
    case TileGlyph::Headset:
      iconIn(r, icon_cc_w_headphones, sx, sy, kWideDisc, kWideDisc, ink);
      break;
    default:
      iconIn(r, icon_cc_w_wifi, sx, sy, kWideDisc, kWideDisc, ink);
      break;
  }
  const int tx = rect.x + kWidePad + kWideDisc + kWideTextGap;
  const int tw = rect.x + rect.width - kWidePad - tx;
  const int bodyH = r.getLineHeight(UI_10_FONT_ID), smallH = r.getLineHeight(SMALL_FONT_ID);
  const int top = rect.y + (rect.height - bodyH - smallH) / 2;
  text(r, UI_10_FONT_ID, tx, top, tile.line1, tw, true);
  text(r, SMALL_FONT_ID, tx, top + bodyH, tile.line2, tw, true);
}

void drawCard(const GfxRenderer& r, const Model& m, const Layout& l) {
  const nowplaying::Snapshot& np = *m.np;
  const Rect& card = l.cardRect;
  fillRounded(r, card.x, card.y, card.width, card.height, kCardR, true);
  const int x0 = card.x + kCardPad, y0 = card.y + kCardPad;
  const int inner = card.width - 2 * kCardPad;
  const int smallH = r.getLineHeight(SMALL_FONT_ID);

  // Source (glyph + label) on the left, the output chip on the right.
  const freeink::Icon& srcSmall = np.source == nowplaying::Source::Radio     ? icon_cc_n_radio
                                  : np.source == nowplaying::Source::Podcast ? icon_cc_n_podcast
                                                                             : icon_cc_n_music;
  iconIn(r, srcSmall, x0, y0 + (kChipH - srcSmall.h) / 2, srcSmall.w, srcSmall.h, false);
  const Rect& chip = l.chip;
  const int labelX = x0 + srcSmall.w + kSourceGap;
  text(r, SMALL_FONT_ID, labelX, y0 + (kChipH - smallH) / 2, m.sourceLabel, chip.x - kSourceGap - labelX, false);
  const freeink::Icon& out = np.route == nowplaying::Route::Headset ? icon_cc_n_head : icon_cc_n_speaker;
  fillRounded(r, chip.x, chip.y, chip.width, chip.height, chip.height / 2, false);
  fillRounded(r, chip.x + kChipBorder, chip.y + kChipBorder, chip.width - 2 * kChipBorder,
              chip.height - 2 * kChipBorder, chip.height / 2 - kChipBorder, true);
  iconIn(r, out, chip.x + kChipLead, chip.y + (kChipH - out.h) / 2, out.w, out.h, false);
  const int outX = chip.x + kChipLead + out.w + kChipIconGap;
  text(r, SMALL_FONT_ID, outX, chip.y + (kChipH - smallH) / 2, m.outputName, chip.x + chip.width - kChipTrail - outX,
       false);

  // Art block: white, the source glyph in it.
  const int ay = y0 + kChipH + kChipToArt;
  fillRounded(r, x0, ay, kArt, kArt, kArtR, false);
  const freeink::Icon& srcBig = np.source == nowplaying::Source::Radio     ? icon_cc_src_radio
                                : np.source == nowplaying::Source::Podcast ? icon_cc_src_podcast
                                                                           : icon_cc_src_music;
  iconIn(r, srcBig, x0, ay, kArt, kArt, true);

  // Title and subtitle beside it.
  const int titleH = r.getLineHeight(UI_12_FONT_ID), bodyH = r.getLineHeight(UI_10_FONT_ID);
  const int tx = x0 + kArt + kArtToText;
  const int tw = x0 + inner - tx;
  const int ty = ay + (kArt - (titleH + kTitleGap + bodyH)) / 2;
  text(r, UI_12_FONT_ID, tx, ty, np.title, tw, false);
  text(r, UI_10_FONT_ID, tx, ty + titleH + kTitleGap, np.subtitle, tw, false);

  // Progress and times (not for a live stream).
  const int py = ay + kArt + kArtToProgress;
  if (np.durationMs > 0) {
    r.fillRect(x0, py + (kProgressH - kProgressTrack) / 2, inner, kProgressTrack, false);
    const uint32_t pos = std::min(np.positionMs, np.durationMs);
    const int fw = static_cast<int>((static_cast<uint64_t>(inner) * pos + np.durationMs / 2) / np.durationMs);
    r.fillRect(x0, py, fw, kProgressH, false);
    disc(r, x0 + fw, py + kProgressH / 2, kKnob, false);
    char left[16], right[16];
    clockText(left, sizeof(left), pos);
    clockText(right, sizeof(right), np.durationMs);
    const int timeY = py + kProgressH + kTimeGap;
    r.drawText(SMALL_FONT_ID, x0, timeY, left, false);
    r.drawText(SMALL_FONT_ID, x0 + inner - r.getTextWidth(SMALL_FONT_ID, right), timeY, right, false);
  }

  // Transport: previous / skip back, a white disc with play or pause, next / skip forward.
  const bool podcast = np.source == nowplaying::Source::Podcast;
  const freeink::Icon& prev = podcast ? icon_cc_back_l : icon_cc_prev_l;
  const freeink::Icon& next = podcast ? icon_cc_fwd_l : icon_cc_next_l;
  iconIn(r, prev, l.prev.x, l.prev.y, l.prev.width, l.prev.height, false);
  const int ccx = l.play.x + l.play.width / 2, ccy = l.play.y + l.play.height / 2;
  disc(r, ccx, ccy, kPlayD, false);
  iconIn(r, np.state == nowplaying::State::Playing ? icon_cc_pause_l : icon_cc_play_l, l.play.x, l.play.y,
         l.play.width, l.play.height, true);
  iconIn(r, next, l.next.x, l.next.y, l.next.width, l.next.height, false);
  if (podcast) {
    // The seconds inside the circular arrows.
    for (int i = 0; i < 2; ++i) {
      const Rect& slot = i ? l.next : l.prev;
      const char* secs = i ? "30" : "15";
      const int w = r.getTextWidth(SMALL_FONT_ID, secs);
      r.drawText(SMALL_FONT_ID, slot.x + (slot.width - w) / 2, slot.y + (slot.height - smallH) / 2, secs, false);
    }
  }
}

void drawNotice(const GfxRenderer& r, const Model& m, const Rect& rect) {
  if (m.raised)
    fillRounded(r, rect.x, rect.y, rect.width, rect.height, rect.height / 2, false);
  else
    outlined(r, rect.x, rect.y, rect.width, rect.height, rect.height / 2, kLine);
  const freeink::Icon& alert = icon_cc_alert;
  const freeink::Icon& chevron = icon_cc_chevron;
  iconIn(r, alert, rect.x + kNoticeInset, rect.y + (rect.height - alert.h) / 2, alert.w, alert.h, true);
  const int chevronX = rect.x + rect.width - kNoticeInset - chevron.w;
  iconIn(r, chevron, chevronX, rect.y + (rect.height - chevron.h) / 2, chevron.w, chevron.h, true);
  const int nx = rect.x + kNoticeInset + alert.w + kNoticeIconGap;
  text(r, SMALL_FONT_ID, nx, rect.y + (rect.height - r.getLineHeight(SMALL_FONT_ID)) / 2, m.notice,
       chevronX - kNoticeTextGap - nx, true);
}

}  // namespace

Layout layout(const GfxRenderer& renderer, const Model& model) {
  Layout l;
  l.width = renderer.getScreenWidth();
  l.height = renderer.getScreenHeight();
  l.columns = l.width > l.height;
  const Columns col = columns(l.width, l.columns);

  const int headerY = kStripBottom + kHeaderTopGap;
  l.settings = Rect{l.width - kMargin - kHeaderSlot, headerY, kHeaderSlot + kMargin, kHeaderSlot};

  // Tiles: each half of column A, the gutter on its centre line.
  const int wideY = headerY + kHeaderH + kWideTopGap;
  const int half = (col.aw - kGap) / 2;
  if (model.headsetTile) {
    l.tiles[0] = Rect{col.ax, wideY, half, kWideH};
    l.tiles[1] = Rect{col.ax + col.aw - half, wideY, half, kWideH};
  } else {
    l.tiles[0] = Rect{col.ax, wideY, col.aw, kWideH};
  }

  // Round keys.
  const int roundY = wideY + kWideH + kRoundTopGap;
  l.keyCount = std::min<uint8_t>(model.keyCount, kMaxKeys);
  const int span = col.aw - 2 * kRoundInset - kRoundD;
  const int n = l.keyCount;
  const int pitch = n > 1 ? span / (n - 1) : col.aw;
  l.keyCy = roundY + kRoundD / 2;
  for (int i = 0; i < n; ++i) {
    const int cx = n > 1 ? col.ax + kRoundInset + kRoundD / 2 + (span * i + (n - 1) / 2) / (n - 1)
                         : col.ax + col.aw / 2;
    l.keyCx[i] = cx;
    const int left = std::max(0, cx - pitch / 2);
    l.keyCells[i] = Rect{left, roundY - kKeyPad, std::min(l.width, cx + pitch / 2) - left, kRoundD + 2 * kKeyPad};
  }
  int y = roundY + kRoundD;

  // Sliders.
  l.sliderCount = std::min<uint8_t>(model.sliderCount, kMaxSliders);
  if (l.sliderCount) {
    const int top = y + kSlidersTopGap;
    for (int i = 0; i < l.sliderCount; ++i) {
      const int sy = top + i * (kSliderH + kSliderGap);
      const int tx0 = col.ax + kSliderDisc + kTrackGap;
      const int tw = col.ax + col.aw - tx0;
      l.track[i] = Rect{tx0, sy + (kSliderH - kTrackH) / 2, tw, kTrackH};
      // The icon disc is a button (from half the margin left of it to half the gap right of it); the track's
      // touch rect takes over there and runs to the right margin. Both reach half a gap above and below the row.
      const int iconX = col.ax - kMargin / 2;
      const int trackX = tx0 - kTrackGap / 2;
      l.sliderIcon[i] = Rect{iconX, sy - kSliderGap / 2, trackX - iconX, kSliderH + kSliderGap};
      l.sliderTouch[i] = Rect{trackX, sy - kSliderGap / 2, col.ax + col.aw - trackX, kSliderH + kSliderGap};
    }
    y = top + l.sliderCount * kSliderH + (l.sliderCount - 1) * kSliderGap;
  }
  int endA = y;

  // Card and notice: under the sliders in portrait, at the top of column B in landscape.
  int yb = l.columns ? wideY : y;
  bool first = true;
  l.card = hasCard(model);
  if (l.card) {
    const int cardY = yb + (l.columns && first ? 0 : kCardTopGap);
    l.cardRect = Rect{col.bx, cardY, col.bw, cardHeight(renderer)};
    const int x0 = col.bx + kCardPad, inner = col.bw - 2 * kCardPad;
    const freeink::Icon& out = model.np->route == nowplaying::Route::Headset ? icon_cc_n_head : icon_cc_n_speaker;
    // The chip fits its label, up to half the card.
    const int labelW = std::min(renderer.getTextWidth(SMALL_FONT_ID, model.outputName),
                                inner / 2 - (kChipLead + out.w + kChipIconGap + kChipTrail));
    const int chipW = kChipLead + out.w + kChipIconGap + std::max(0, labelW) + kChipTrail;
    l.chip = Rect{x0 + inner - chipW, cardY + kCardPad, chipW, kChipH};
    const int ccy = cardY + l.cardRect.height - kCardPad - kPlayD / 2;
    const int ccx = col.bx + col.bw / 2;
    l.prev = Rect{ccx - kCtrlPitch - kPlayD / 2, ccy - kPlayD / 2, kPlayD, kPlayD};
    l.play = Rect{ccx - kPlayD / 2, ccy - kPlayD / 2, kPlayD, kPlayD};
    l.next = Rect{ccx + kCtrlPitch - kPlayD / 2, ccy - kPlayD / 2, kPlayD, kPlayD};
    yb = cardY + l.cardRect.height;
    first = false;
  }
  l.notice = model.notice && *model.notice;
  if (l.notice) {
    const int noticeY = yb + (l.columns && first ? 0 : kNoticeTopGap);
    l.noticeRect = Rect{col.bx, noticeY, col.bw, kNoticeH};
    yb = noticeY + kNoticeH;
  }
  l.contentEnd = l.columns ? std::max(endA, yb) : yb;
  l.contentBottom = l.contentEnd + kBottomPad;
  return l;
}

void draw(const GfxRenderer& r, const Model& m, const Layout& l, const int sheetBottom) {
  const int w = l.width;
  // The sheet: white from the top edge down to sheetBottom (raised: the controls' shadows on it; both possibly laid
  // already), the device's status strip on it.
  if (!m.sheetLaid) {
    r.fillRect(0, 0, w, sheetBottom, false);
    if (m.raised) drawShadows(r, m, l);
  }
  GUI.drawHeader(r, Rect{0, UITheme::getInstance().getMetrics().topPadding, w, MainTabs::statusBarHeight}, nullptr,
                 nullptr, false);

  // Header: the date, and the settings icon with its ink on the right margin.
  const int headerY = kStripBottom + kHeaderTopGap;
  text(r, UI_12_FONT_ID, kMargin, headerY + (kHeaderH - r.getLineHeight(UI_12_FONT_ID)) / 2, m.date,
       w - 2 * kMargin - kHeaderSlot, true);
  const freeink::Icon& gear = icon_cc_h_settings;
  const int gearX = w - kMargin - inkRight(gear);
  const int slotY = headerY + (kHeaderH - kHeaderSlot) / 2;
  ui::keys::drawBits(r, gear.bits, gear.w, gear.h, gearX, slotY + (kHeaderSlot - gear.h) / 2, true);

  drawTile(r, m, m.wifi, l.tiles[0]);
  if (m.headsetTile) drawTile(r, m, m.headset, l.tiles[1]);

  // Round keys: black with a white glyph while on, an outlined ring otherwise (the refresh key is an
  // action and never on).
  for (int i = 0; i < l.keyCount; ++i) {
    const int cx = l.keyCx[i], cy = l.keyCy;
    const bool on = m.keyOn[i] && m.keys[i] != Key::Refresh;
    if (on)
      disc(r, cx, cy, kRoundD, true);
    else if (m.raised)
      disc(r, cx, cy, kRoundD, false);
    else
      ring(r, cx, cy, kRoundD, kLine);
    iconIn(r, keyIcon(m.keys[i]), cx - kRoundD / 2, cy - kRoundD / 2, kRoundD, kRoundD, !on);
  }

  // Sliders.
  for (int i = 0; i < l.sliderCount; ++i) {
    const Rect& t = l.track[i];
    const int rowY = t.y - (kSliderH - kTrackH) / 2;
    const int dcx = t.x - kTrackGap - kSliderDisc / 2, dcy = rowY + kSliderH / 2;
    const bool on = m.sliderOn[i];
    if (on)
      disc(r, dcx, dcy, kSliderDisc, true);
    else if (m.raised)
      disc(r, dcx, dcy, kSliderDisc, false);
    else
      ring(r, dcx, dcy, kSliderDisc, kLine);
    iconIn(r, sliderIcon(m.sliders[i], m.volumeOnHeadset, on), dcx - kSliderDisc / 2, dcy - kSliderDisc / 2,
           kSliderDisc, kSliderDisc, !on);
    if (m.raised)
      fillRounded(r, t.x, t.y, t.width, t.height, kTrackR, false);
    else
      outlined(r, t.x, t.y, t.width, t.height, kTrackR, kLine);
    const int level = std::min<int>(m.levels[i], 100);
    const int fw = std::max(2 * kTrackR, (t.width * level + 50) / 100);
    fillRounded(r, t.x, t.y, fw, t.height, kTrackR, true);
    const int bx = t.x + fw + kLevelGap;
    if (bx + kLevelBar < t.x + t.width - kTrackR) {
      r.fillRect(t.x + fw, t.y + kLine, kLevelGap, t.height - 2 * kLine, false);
      fillRounded(r, bx, t.y - kLevelOver, kLevelBar, t.height + 2 * kLevelOver, kLevelBar / 2, true);
    }
  }

  if (l.card) drawCard(r, m, l);
  if (l.notice) drawNotice(r, m, l.noticeRect);

  // The edge under the sheet (the page, or the frosted page, stays visible below it) and the grabber. Raised: no
  // rule, the sheet's soft shadow on the page instead.
  if (m.raised) {
    const int bottom = std::min(l.height, sheetBottom + kEdgeShadow);
    for (int y = sheetBottom; y < bottom; ++y) {
      const float t = 1.0f - static_cast<float>(y - sheetBottom) / kEdgeShadow;
      const int level = static_cast<int>(kEdgeShadowPeak * t * t + 0.5f);
      for (int x = 0; x < w; ++x)
        if (level > kBayer[y & 3][x & 3]) r.drawPixel(x, y, true);
    }
  } else {
    r.fillRect(0, sheetBottom, w, kEdge, true);
  }
  fillRounded(r, (w - kGrabW) / 2, sheetBottom - kGrabFromBottom, kGrabW, kGrabH, kGrabH / 2, true);
}

void drawShadows(const GfxRenderer& r, const Model& m, const Layout& l) {
  for (int i = 0; i < 2; ++i) softShadow(r, l.tiles[i], kWideR);
  for (int i = 0; i < l.keyCount; ++i) softShadow(r, discRect(l.keyCx[i], l.keyCy, kRoundD), kRoundD / 2);
  for (int i = 0; i < l.sliderCount; ++i) {
    const Rect& t = l.track[i];
    const int rowY = t.y - (kSliderH - kTrackH) / 2;
    softShadow(r, discRect(t.x - kTrackGap - kSliderDisc / 2, rowY + kSliderH / 2, kSliderDisc), kSliderDisc / 2);
    softShadow(r, t, kTrackR);
  }
  if (l.card) softShadow(r, l.cardRect, kCardR);
  if (l.notice) softShadow(r, l.noticeRect, l.noticeRect.height / 2);
  (void)m;
}

bool sameShapes(const Layout& a, const Layout& b) {
  const auto same = [](const Rect& p, const Rect& q) {
    return p.x == q.x && p.y == q.y && p.width == q.width && p.height == q.height;
  };
  if (a.width != b.width || a.height != b.height || a.keyCount != b.keyCount || a.keyCy != b.keyCy ||
      a.sliderCount != b.sliderCount || a.card != b.card || a.notice != b.notice)
    return false;
  for (int i = 0; i < 2; ++i)
    if (!same(a.tiles[i], b.tiles[i])) return false;
  for (int i = 0; i < a.keyCount; ++i)
    if (a.keyCx[i] != b.keyCx[i]) return false;
  for (int i = 0; i < a.sliderCount; ++i)
    if (!same(a.track[i], b.track[i])) return false;
  return (!a.card || same(a.cardRect, b.cardRect)) && (!a.notice || same(a.noticeRect, b.noticeRect));
}

uint8_t sliderLevel(const Layout& l, const int index, const int x) {
  if (index < 0 || index >= l.sliderCount) return 0;
  const Rect& t = l.track[index];
  const int span = std::max(1, t.width - 2 * kSliderEndZone);
  const int level = ((x - t.x - kSliderEndZone) * 100 + span / 2) / span;
  return static_cast<uint8_t>(std::clamp(level, 0, 100));
}

}  // namespace ui::cc
