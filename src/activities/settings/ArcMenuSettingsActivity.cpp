#include "ArcMenuSettingsActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <bobo/input.h>
#include <bobo/log.h>
#include <bobo/os.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "CrossPointSettings.h"
#include "activities/ActivityManager.h"
#include "activities/MainTab.h"
#include "activities/boboread/BoBoFlatUi.h"
#include "components/ArcMenu.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "components/icons/headerIcons.h"
#include "fontIds.h"
#include "pet/PetArt.h"

namespace {
using Button = MappedInputManager::Button;
namespace flat = boboread::flat;

// arcset.py SPEC, (s3, plus); the SiFli port takes the plus values (4.7" logical geometry).
constexpr int kMargin = ui::pick(24, 30);
constexpr int kBarTopGap = ui::pick(6, 8);        // status strip -> top bar (= BoBoDetailUi)
constexpr int kBarH = ui::pick(48, 56);
constexpr int kCaptionTopGap = ui::pick(14, 18);  // top bar bottom -> caption line box
constexpr int kChipH = ui::pick(48, 56);
constexpr int kChipGap = ui::pick(24, 30);
constexpr int kChipUnderlineH = ui::pick(2, 3);
constexpr int kChipUnderlineGap = ui::pick(4, 6);
constexpr int kFrameTopGap = ui::pick(14, 18);    // chip row bottom -> picture top
constexpr int kFrameR = ui::pick(12, 16);
constexpr int kFrameStroke = ui::pick(2, 3);
constexpr int kArcStroke = ui::pick(3, 4);
constexpr int kArrow = ui::pick(12, 16);
constexpr int kRay = ui::pick(1, 2);
constexpr int kDash = ui::pick(6, 8);
constexpr int kDashGap = ui::pick(5, 6);
constexpr int kLabelGap = ui::pick(6, 8);
constexpr int kTextTopGap = ui::pick(18, 24);     // picture bottom -> explanation
constexpr int kParaGap = ui::pick(8, 10);
constexpr int kMenuEdge = 2;                      // the small menu's outer edge
constexpr int kMenuTrack = ui::pick(1, 2);        // and its track line
constexpr float kFrameFrac = 0.50f;               // picture width / screen width
constexpr float kZoneBottom = 0.88f;  // the start zone stops 12 % above the bottom: no room there to swipe down
constexpr int kBodyFont = UI_10_FONT_ID;
constexpr int kSmallFont = SMALL_FONT_ID;

int ir(const float v) { return static_cast<int>(std::lround(v)); }

struct Pt {
  float x, y;
};

void polyline(const GfxRenderer& r, const Pt* p, const int n, const int width) {
  for (int i = 1; i < n; ++i) r.drawLine(ir(p[i - 1].x), ir(p[i - 1].y), ir(p[i].x), ir(p[i].y), width, true);
}

// A filled triangle with its tip at `tip`, pointing along (ux, uy) (arcset.py arrow_head).
void arrowHead(const GfxRenderer& r, const Pt tip, const float ux, const float uy, const float size) {
  const float bx = tip.x - ux * size, by = tip.y - uy * size, nx = -uy, ny = ux, w = size * 0.55f;
  const int xs[3] = {ir(tip.x), ir(bx + nx * w), ir(bx - nx * w)};
  const int ys[3] = {ir(tip.y), ir(by + ny * w), ir(by - ny * w)};
  r.fillPolygon(xs, ys, 3, true);
}

// Horizontal dashes from x0 toward x1, `width` px thick, centred on y (arcset.py dashed()).
void dashedH(const GfxRenderer& r, const float x0, const float x1, const float y, const int width) {
  const float len = std::fabs(x1 - x0), dir = x1 >= x0 ? 1.0f : -1.0f;
  const int top = ir(y - width / 2.0f);
  for (float t = 0; t < len; t += kDash + kDashGap) {
    const float a = x0 + dir * t, b = x0 + dir * std::min(len, t + kDash);
    const int xa = ir(std::min(a, b)), xb = ir(std::max(a, b));
    if (xb > xa) r.fillRect(xa, top, xb - xa, width, true);
  }
}

pet::Pose happy() {
  pet::Pose p;
  p.face = pet::Face::Happy;
  p.form = "dango";
  return p;
}

// The recognizer's window for a hand, in whole degrees (the picture's labels and the text).
int windowLo(const bool left) { return ir(left ? arcmenu::kSwipe.leftMinDeg : arcmenu::kSwipe.minDeg); }
int windowHi(const bool left) { return ir(left ? arcmenu::kSwipe.leftMaxDeg : arcmenu::kSwipe.maxDeg); }
}  // namespace

void ArcMenuSettingsActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

void ArcMenuSettingsActivity::loop() {
  if (mappedInput.wasReleased(Button::Back)) {  // the key and the back swipe
    finish();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (back_.contains(x, y)) {  // the top bar's arrow
      finish();
      return;
    }
    for (int i = 0; i < 2; ++i)
      if (chips_[i].contains(x, y)) choose(i);
    return;
  }
  // Key mode: Up / Left = 右手, Down / Right = 左手 (the selection moves with the keys).
  if (mappedInput.wasPressed(Button::Up) || mappedInput.wasPressed(Button::Left))
    choose(0);
  else if (mappedInput.wasPressed(Button::Down) || mappedInput.wasPressed(Button::Right))
    choose(1);
}

void ArcMenuSettingsActivity::choose(const int hand) {
  if (SETTINGS.arcMenuHand == hand) return;
  changedAt_ = bobo::os::now_ms();
  SETTINGS.arcMenuHand = static_cast<uint8_t>(hand);
  SETTINGS.saveToFile();
  requestUpdate();
}

void ArcMenuSettingsActivity::render(RenderLock&&) {
  const uint32_t t0 = bobo::os::now_ms();
  const int W = renderer.getScreenWidth(), H = renderer.getScreenHeight();
  const int barY = flat::kStripBottom + kBarTopGap;
  const int top = barY + kBarH;
  // A switch redraws only below the top bar (the frame still holds this page); anything else draws it all.
  const bool partial = drawn_ && activityManager.retainsFrameFor(this);
  if (partial) {
    renderer.fillRect(0, top, W, H - top, false);
  } else {
    renderer.clearScreen();
    // The status strip alone (as on the BoBo阅读 pages), then the flat top bar: the arrow's leftmost ink on the
    // margin, the title centred in the bar, no rule under it (arcset.py top bar = BoBoDetailUi).
    const auto& metrics = UITheme::getInstance().getMetrics();
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, W, MainTabs::statusBarHeight}, nullptr, nullptr, false);
    const int slotY = barY + (kBarH - flat::kSlot) / 2;
    const flat::Box slot = flat::opticalSlot(icon_header_back_40, kMargin, slotY, flat::kSlot, flat::kSlot, true);
    flat::iconInSlot(renderer, icon_header_back_40, slot);
    back_ = Box{slot.x, slot.y, slot.w, slot.h};
    const char* title = tr(STR_ARC_MENU);
    flat::drawText(renderer, UI_12_FONT_ID, (W - flat::textWidth(renderer, UI_12_FONT_ID, title)) / 2,
                   barY + (kBarH - renderer.getLineHeight(UI_12_FONT_ID)) / 2, title);
  }
  drawBody(top);
  const uint32_t t1 = bobo::os::now_ms();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  const uint32_t t2 = bobo::os::now_ms();
  if (partial && changedAt_)
    LOG_INF("ARCSET", "hand=%d: input->visible %lu ms (draw %lu, refresh %lu)", SETTINGS.arcMenuHand,
            static_cast<unsigned long>(t2 - changedAt_), static_cast<unsigned long>(t1 - t0),
            static_cast<unsigned long>(t2 - t1));
  else
    LOG_INF("ARCSET", "shown hand=%d (draw %lu, refresh %lu ms)", SETTINGS.arcMenuHand,
            static_cast<unsigned long>(t1 - t0), static_cast<unsigned long>(t2 - t1));
  changedAt_ = 0;
  drawn_ = true;
}

void ArcMenuSettingsActivity::drawBody(const int top) const {
  const GfxRenderer& r = renderer;
  const int W = r.getScreenWidth(), H = r.getScreenHeight();
  const bool left = SETTINGS.arcMenuHand != 0;
  // 惯用手 and the two chips: the library filters' chip row (text, the current one underlined).
  const int cy = top + kCaptionTopGap;
  flat::drawText(r, kSmallFont, kMargin, cy, tr(STR_ARC_HAND));
  const int fy = cy + r.getLineHeight(kSmallFont);
  const int bodyH = r.getLineHeight(kBodyFont);
  const int ty = fy + (kChipH - bodyH) / 2;
  const char* labels[2] = {tr(STR_HAND_RIGHT), tr(STR_HAND_LEFT)};
  int x = kMargin;
  for (int i = 0; i < 2; ++i) {
    const int w = flat::textWidth(r, kBodyFont, labels[i]);
    flat::drawText(r, kBodyFont, x, ty, labels[i]);
    if (i == (left ? 1 : 0)) r.fillRect(x, ty + bodyH + kChipUnderlineGap, w, kChipUnderlineH, true);
    chips_[i] = Box{x - kChipGap / 2, fy, w + kChipGap, kChipH};
    x += w + kChipGap;
  }
  // The picture: half the screen wide, the screen's proportions, centred.
  const int fw = ir(W * kFrameFrac), fh = ir(H * (static_cast<float>(fw) / W)), fx = (W - fw) / 2;
  const int fyy = fy + kChipH + kFrameTopGap;
  drawPicture(fx, fyy, fw, fh, left);
  // The explanation, with the recognizer's window; boards without an AI key also open the menu with Up + Down.
  char text[320];
  const char* paras[3] = {left ? tr(STR_ARC_LEFT_1) : tr(STR_ARC_RIGHT_1), nullptr, nullptr};
  snprintf(text, sizeof(text), left ? tr(STR_ARC_LEFT_2) : tr(STR_ARC_RIGHT_2), windowLo(left), windowHi(left));
  paras[1] = text;
  if (!bobo::input::caps().aiKey) paras[2] = tr(STR_ARC_CHORD);
  int y = fyy + fh + kTextTopGap;
  for (const char* p : paras) {
    if (!p) continue;
    for (const auto& line : flat::wrap(r, kBodyFont, p, W - 2 * kMargin, 4, true)) {
      if (y + bodyH > H) break;
      flat::drawText(r, kBodyFont, kMargin, y, line);
      y += bodyH;
    }
    y += kParaGap;
  }
}

void ArcMenuSettingsActivity::drawPicture(const int fx, const int fy, const int fw, const int fh, const bool left) const {
  const GfxRenderer& r = renderer;
  const float s = static_cast<float>(fw) / r.getScreenWidth();
  // Start zone: the recognizer's outer fraction of the width on the holding side, light-grey dither, clear of the
  // rounded corners at the top and of the bottom 12 %.
  const int zw = ir(fw * arcmenu::kSwipe.sideFrac);
  const int zx = left ? fx + kFrameStroke : fx + fw - kFrameStroke - zw;
  const int zy0 = fy + kFrameR, zy1 = fy + ir(fh * kZoneBottom);
  r.fillRectDither(zx, zy0, zw, zy1 - zy0, Color::LightGray);
  r.drawRoundedRect(fx, fy, fw, fh, kFrameStroke, kFrameR, true);

  // The menu, small, in the holding corner: its own layout and raster at the picture's scale (keys without
  // glyphs), 团子 x1 with a 1 px halo from PetArt.
  constexpr arcmenu::Spec full = ui::pick(arcmenu::kSpecS3, arcmenu::kSpecPlus);
  const arcmenu::Spec mini{static_cast<int16_t>(ir(full.rMid * s)), static_cast<int16_t>(ir(full.band * s)),
                           static_cast<int16_t>(ir(full.disc * s)), kMenuEdge, kMenuTrack, 0, 0, 1, 1};
  const pet::PetArt& art = pet::activeArt();
  const pet::ArtRect petSize = art.drawCentered(nullptr, happy(), 0.0f, 0.0f, 1, 1);
  const arcmenu::Layout l = arcmenu::layout(mini, left ? arcmenu::Hand::Left : arcmenu::Hand::Right, fw, fy + fh,
                                            petSize.w, petSize.h, fx);
  const arcmenu::Raster raster(l);
  for (int y = l.bounds.y; y < l.bounds.y + l.bounds.h; ++y)
    raster.row(y, l.bounds.x, l.bounds.x + l.bounds.w, [&r, y](const int x, const int len, const arcmenu::Paint p) {
      r.fillRect(x, y, len, 1, p == arcmenu::Paint::Black);
    });
  art.drawCentered(&renderer, happy(), l.petX, l.petY, 1, 1);

  // An example thumb arc (arcset.py): a quadratic curve from the start zone to the other side, bulging away from
  // the holding corner, with an arrow head. Positions are fractions of the picture from the holding side.
  const float sgn = left ? 1.0f : -1.0f, hx0 = left ? fx : fx + fw;
  const auto fpt = [&](const float xr, const float yr) { return Pt{hx0 + sgn * xr * fw, fy + yr * fh}; };
  const Pt s0 = left ? fpt(0.15f, 0.22f) : fpt(0.15f, 0.25f);
  const Pt e0 = left ? fpt(0.62f, 0.62f) : fpt(0.70f, 0.55f);
  const float dxs = e0.x - s0.x, dys = e0.y - s0.y, nl = std::hypot(dxs, dys);
  float nx = -dys / nl, ny = dxs / nl;
  if (ny > 0) {
    nx = -nx;
    ny = -ny;
  }
  const Pt c0{(s0.x + e0.x) / 2 + nx * 0.18f * nl, (s0.y + e0.y) / 2 + ny * 0.18f * nl};
  Pt pts[49], shaft[49];
  for (int i = 0; i < 49; ++i) {
    const float t = i / 48.0f, u = 1 - t;
    pts[i] = Pt{u * u * s0.x + 2 * u * t * c0.x + t * t * e0.x, u * u * s0.y + 2 * u * t * c0.y + t * t * e0.y};
  }
  const Pt end = pts[48];
  int n = 0;
  for (const Pt& p : pts)
    if (std::hypot(p.x - end.x, p.y - end.y) > kArrow * 0.8f) shaft[n++] = p;
  polyline(r, shaft, n, kArcStroke);
  const float tx = pts[48].x - pts[46].x, tyy = pts[48].y - pts[46].y, tl = std::hypot(tx, tyy);
  arrowHead(r, end, tx / tl, tyy / tl, kArrow);

  // The allowed direction at the start: a dashed horizontal, rays at the window's limits, a small angle arc.
  const Pt S = pts[0];
  const float rl = 0.40f * fw, ra = 0.20f * fw;
  dashedH(r, S.x, S.x + sgn * rl, S.y, kRay);
  const int degs[2] = {windowLo(left), windowHi(left)};
  Pt rayEnd[2];
  for (int k = 0; k < 2; ++k) {
    const float a = degs[k] * 3.14159265f / 180.0f;
    rayEnd[k] = Pt{S.x + sgn * rl * std::cos(a), S.y + rl * std::sin(a)};
    const Pt seg[2] = {S, rayEnd[k]};
    polyline(r, seg, 2, kRay);
  }
  Pt arc[25];
  for (int i = 0; i < 25; ++i) {
    const float a = (degs[0] + (degs[1] - degs[0]) * i / 24.0f) * 3.14159265f / 180.0f;
    arc[i] = Pt{S.x + sgn * ra * std::cos(a), S.y + ra * std::sin(a)};
  }
  polyline(r, arc, 25, kRay);

  // Left hand: the flatter swipe from the left edge stays Back.
  const int lh = r.getLineHeight(kSmallFont);
  if (left) {
    const int byy = fy + ir(fh * 0.16f), bx0 = fx + kFrameStroke + 2, bx1 = fx + ir(fw * 0.46f);
    dashedH(r, static_cast<float>(bx0), bx1 - kArrow * 0.8f, static_cast<float>(byy), kArcStroke - 1);
    arrowHead(r, Pt{static_cast<float>(bx1), static_cast<float>(byy)}, 1.0f, 0.0f, kArrow * 0.8f);
    flat::drawText(r, kSmallFont, bx0 + kLabelGap, byy - lh - kLabelGap / 2, tr(STR_ARC_BACK));
  }

  // Labels: 起手区 outside the frame on the holding side with a short tick, the degrees at the rays' ends.
  const char* zone = tr(STR_ARC_START_AREA);
  const int zoneW = flat::textWidth(r, kSmallFont, zone);
  flat::drawText(r, kSmallFont, left ? fx - kLabelGap - zoneW : fx + fw + kLabelGap, zy0, zone);
  r.fillRect(left ? fx - kLabelGap + 2 : fx + fw, zy0 + lh / 2, kLabelGap - 2, kRay, true);
  for (int k = 0; k < 2; ++k) {
    char t[12];
    snprintf(t, sizeof(t), "%d\xC2\xB0", degs[k]);
    const int tw = flat::textWidth(r, kSmallFont, t);
    flat::drawText(r, kSmallFont, ir(rayEnd[k].x + (left ? kLabelGap : -kLabelGap - tw)), ir(rayEnd[k].y - lh / 2.0f),
                   t);
  }
}
