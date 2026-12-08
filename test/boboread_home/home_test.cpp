// Host contract of BoBo阅读's 首页 / 书库 geometry (BoBoFlatLayout.h) and the
// home targets (BoBoReadHome.h) against the round-3 mockups' layout JSON
// ({home,library}-r3-{s3,plus}.layout.json).
// Build twice: -DFREEINK_DEVICE_METALIO_EINK4PLUS=0 / =1 (run.sh).
#include <cassert>
#include <cstdio>

#include "activities/boboread/BoBoFlatLayout.h"
#include "activities/boboread/BoBoReadHome.h"

namespace L = boboread::layout;
using boboread::home::Hits;
using boboread::home::Target;

namespace {
void homeMatchesMockup() {
  if constexpr (ui::kLargeScreen) {
    // home-r3-plus: tab bar 1136..1206.
    const auto h = L::home(684, 1136);
    assert(h.cw == 196 && h.ch == 294 && h.hw == 245 && h.hh == 367);
    assert(h.heroY == 68 && h.gridY == 475 && h.row(1) == 799);
    assert(h.col(0) == 30 && h.col(1) == 244 && h.col(2) == 458);
    assert(h.textX == 305 && h.textW == 349);
  } else {
    // home-r3-s3: tab bar 738..794.
    const auto h = L::home(480, 738);
    assert(h.cw == 133 && h.ch == 199 && h.hw == 146 && h.hh == 218);
    assert(h.heroY == 54 && h.gridY == 300 && h.row(1) == 523);
    assert(h.col(0) == 24 && h.col(1) == 173 && h.col(2) == 322);
    assert(h.textX == 194 && h.textW == 262);
  }
  // A short screen keeps 10 px above the tab bar: the hero shrinks first.
  const int width = ui::pick(480, 684);
  const auto tight = L::home(width, ui::pick(700, 1090));
  assert(tight.hw < L::home(width, ui::pick(738, 1136)).hw && tight.hw >= tight.cw);
  assert(tight.row(1) + tight.ch + L::kShadow <= ui::pick(700, 1090) - L::kMinClearance);
}

void libraryMatchesMockup() {
  if constexpr (ui::kLargeScreen) {
    // library-r3-plus: small line 24, 7 rows of 72 x 108 at 192 + 130 i, "1 / 2" at y 1097.
    const auto l = L::library(684, 1136, 24, false, 12);
    assert(l.headerY == 50 && l.filterY == 118 && l.listY == 192);
    assert(l.thumbW == 72 && l.thumbH == 108 && l.pitch == 130 && l.perPage == 7);
    assert(l.textX == 122 && l.indicatorY == 1097);
  } else {
    // library-r3-s3: small line 19, 5 rows of 54 x 81 at 160 + 99 i.
    const auto l = L::library(480, 738, 19, false, 12);
    assert(l.headerY == 40 && l.filterY == 98 && l.listY == 160);
    assert(l.thumbW == 54 && l.thumbH == 81 && l.pitch == 99 && l.perPage == 5);
    assert(l.textX == 94 && l.indicatorY == 679);
  }
  // Covers view: the home grid's covers, whole rows only, never more than the cover cache.
  const auto g = L::library(ui::pick(480, 684), ui::pick(738, 1136), ui::pick(19, 24), true, 12);
  assert(g.columns == 3 && g.perPage % 3 == 0 && g.perPage <= 12 && g.thumbH == g.thumbW * 3 / 2);
}

// 主页's targets (2.5.5): the topmost under a tap, empty boxes never listed,
// the button cursor crossing screens at either end.
void targets() {
  Hits hits;
  hits.screens = 2;
  hits.add(Target::GoalRing, 0, L::Box{352, 40, 48, 48});
  hits.add(Target::Settings, 0, L::Box{408, 40, 48, 48});
  hits.add(Target::Hero, 0, L::Box{24, 141, 432, 140});
  hits.add(Target::HeroMore, 0, L::Box{408, 187, 48, 48});
  hits.add(Target::Recent, 3, L::Box{24, 330, 340, 116});
  hits.add(Target::Year, 0, L::Box{0, 0, 0, 10});  // empty: not a target
  assert(hits.count == 5);
  assert(hits.at(430, 200) == 3);  // the card's "…" wins over the card
  assert(hits.at(100, 200) == 2 && hits.at(5, 5) == -1);
  assert(hits.find(Target::Recent, 3) == 4 && hits.find(Target::Recent, 0) == -1);
  assert(boboread::home::step(hits, 4, 1) == hits.count);  // on into the next screen
  assert(boboread::home::step(hits, 0, -1) == 0);           // the first screen's top stays
  hits.screen = 1;
  assert(boboread::home::step(hits, 0, -1) == -1 && boboread::home::step(hits, 4, 1) == 4);
  for (int i = 0; i < boboread::home::kMaxHits + 4; ++i) hits.add(Target::Week, i, L::Box{0, 0, 1, 1});
  assert(hits.count == boboread::home::kMaxHits);
  static_assert(boboread::home::kCoverSlots <= 12, "HomeCoverCache::MAX_COVERS");
}
}  // namespace

int main() {
  homeMatchesMockup();
  libraryMatchesMockup();
  targets();
  std::printf("%s home/library layout: OK\n", ui::kLargeScreen ? "Plus" : "S3");
  return 0;
}
