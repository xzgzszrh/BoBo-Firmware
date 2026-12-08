// "Dango", the default pet art (S8's procedural 1-bit团子, moved behind the
// PetArt interface unchanged: same 48x48 cells, same pixels at every scale).
// Seven levels add one feature each (sprout, second leaf, shawl, bookmark, ears,
// brow marks); eight faces change eyes, brows and mouth. One still frame.
#include <GfxRenderer.h>

#include <algorithm>

#include "PetArt.h"

namespace pet {
namespace {
constexpr int kCells = 48;

struct Grid {
  GfxRenderer& r;
  int left, top, scale;

  void box(int x, int y, int w, int h, bool ink = true) const {
    r.fillRect(left + x * scale, top + y * scale, w * scale, h * scale, ink);
  }

  void oval(int x, int y, int w, int h, bool ink = true) const {
    for (int row = 0; row < h; ++row) {
      const int dy = 2 * row + 1 - h;
      int inset = 0;
      while (inset < w / 2) {
        const int dx = 2 * inset + 1 - w;
        if (dx * dx * h * h + dy * dy * w * w <= w * w * h * h) break;
        ++inset;
      }
      if (2 * inset < w) box(x + inset, y + row, w - 2 * inset, 1, ink);
    }
  }
};

// Half-widths from the crown (y=11) to the base (y=40): a soft dome,
// broad just above the feet, not a circular head sitting on a second body.
constexpr uint8_t kDome[] = {4, 8, 10, 12, 14, 15, 16, 17, 18, 18, 19, 19, 20, 20, 20,
                             21, 21, 21, 22, 22, 22, 22, 22, 21, 21, 20, 19, 17, 14, 9};
void body(const Grid& g) {
  constexpr int rows = sizeof(kDome) / sizeof(kDome[0]);
  for (int row = 0; row < rows; ++row) {
    const int outer = kDome[row];
    const int inner = (row == 0 || row == rows - 1)
                          ? 0
                          : std::min({outer - 1, int(kDome[row - 1]), int(kDome[row + 1])});
    const int y = 11 + row;
    g.box(24 - outer, y, outer - inner, 1);
    if (inner) g.box(24 - inner, y, 2 * inner, 1, false);
    g.box(24 + inner, y, outer - inner, 1);
  }
}

void sprout(const Grid& g, uint8_t level) {
  g.box(23, 7, 2, 5);
  g.box(20, 6, 3, 2);
  g.box(18, 4, 4, 3);
  if (level < 2) return;
  // Unfurl the second leaf, with one glint of paper along the vein.
  g.box(25, 6, 3, 2);
  g.box(26, 4, 5, 3);
  g.box(28, 2, 6, 3);
  g.box(29, 4, 2, 1, false);
}

void shawl(const Grid& g) {
  for (int i = 0; i < 9; ++i) {
    const int y = 33 + (i + 1) / 2;
    g.box(3 + 2 * i, y, 2, 2);
    g.box(43 - 2 * i, y, 2, 2);
  }
  g.box(21, 38, 6, 2);
  g.box(29, 38, 4, 4);
  g.box(32, 41, 3, 3);
}

void eye(const Grid& g, int x, bool right, Face face) {
  constexpr int y = 22;
  if (face == Face::Love) {
    g.box(x, y + 1, 4, 3);
    g.box(x + 5, y + 1, 4, 3);
    g.box(x, y + 3, 9, 2);
    for (int i = 1; i <= 4; ++i) g.box(x + i, y + 4 + i, 9 - i * 2, 1);
    return;
  }
  if (face == Face::Happy || face == Face::Sleepy) {
    const bool smile = face == Face::Happy;
    g.box(x, y + (smile ? 5 : 3), 2, 2);
    g.box(x + 2, y + 4, 2, 2);
    g.box(x + 4, y + (smile ? 3 : 5), 2, 2);
    g.box(x + 6, y + 4, 2, 2);
    g.box(x + 8, y + (smile ? 5 : 3), 2, 2);
    return;
  }
  if (face == Face::Surprised) {
    g.oval(x - 1, y - 2, 11, 13);
    g.oval(x, y - 1, 9, 11, false);
    g.oval(x + 3, y + 2, 4, 5);
    return;
  }

  const int lift = face == Face::Thinking && right ? 2 : 0;
  g.oval(x, y - lift, 9, 11);
  g.box(x + 2 + (face == Face::Thinking ? 2 : 0), y + 1 - lift, 3, 3, false);
  g.box(x + 6, y + 7 - lift, 2, 2, false);
  if (face == Face::Sad || face == Face::Angry) {
    // Mirrored brows: low toward the nose when cross, high when worried.
    for (int i = 0; i < 4; ++i) {
      const int step = right ? 3 - i : i;
      g.box(x + 2 * i, y - 4 + (face == Face::Angry ? step : 3 - step), 2, 2);
    }
  }
}

// Action marks (placeholders from before the sprite set): closed eyes, sound
// marks either side of the head, thought dots up right, an open mouth.
void closedEyes(const Grid& g) {
  for (int x : {10, 29}) g.box(x, 27, 9, 2);
}
void listenMarks(const Grid& g) {
  for (int side = 0; side < 2; ++side) {
    const int x0 = side ? 43 : 4;
    const int dir = side ? 1 : -1;
    g.box(x0, 19, 1, 4);
    g.box(x0 + 2 * dir, 17, 1, 8);
    g.box(x0 + 4 * dir, 15, 1, 12);
  }
}
void thinkDots(const Grid& g) {
  g.box(36, 7, 2, 2);
  g.box(40, 4, 2, 2);
  g.oval(43, 0, 4, 4);
}
void talkMouth(const Grid& g, int frame) {
  if (frame % 2 == 0) {
    g.oval(20, 29, 8, 7);
    g.oval(22, 31, 4, 3, false);
  } else {
    g.oval(21, 30, 6, 4);
    g.box(23, 31, 2, 2, false);
  }
}

void mouth(const Grid& g, Face face) {
  switch (face) {
    case Face::Happy:
    case Face::Love:
      g.oval(21, 30, 6, 5);
      g.box(23, 33, 2, 1, false);
      break;
    case Face::Surprised:
      g.oval(22, 31, 4, 5);
      g.box(23, 32, 2, 2, false);
      break;
    case Face::Sad:
    case Face::Angry:
      g.box(21, 33, 2, 1);
      g.box(23, 32, 3, 1);
      g.box(26, 33, 1, 1);
      break;
    case Face::Thinking:
      g.box(23, 33, 4, 1);
      g.box(27, 32, 1, 1);
      break;
    case Face::Sleepy:
      g.box(23, 32, 2, 2);
      break;
    default:
      g.box(21, 31, 1, 1);
      g.box(22, 32, 4, 1);
      g.box(26, 31, 1, 1);
      break;
  }
}

class DangoArt final : public PetArt {
 public:
  const char* id() const override { return "dango"; }
  int nativeSize() const override { return kCells; }
  int frameCount(const Pose& pose) const override { return pose.action == Action::Talk ? 2 : 1; }

  // Every form id is drawn as Dango with its level features for now; the form
  // sprites replace this art, not the callers.
  void draw(GfxRenderer& r, const Pose& pose, const ArtRect& rect) const override {
    const int scale = std::min(rect.w, rect.h) / kCells;
    if (scale < 1) return;
    const Face face = pose.face;
    const uint8_t level = pose.level;
    // Hop: the whole body two cells up (nothing is drawn above cell 2 in the idle pose).
    const int lift = pose.action == Action::Hop ? 2 * scale : 0;
    const Grid g{r, rect.x + (rect.w - kCells * scale) / 2, rect.y + (rect.h - kCells * scale) / 2 - lift, scale};
    if (level >= 4) {  // A folded bookmark peeks out from behind the shawl.
      g.box(42, 34, 3, 8);
      g.box(44, 38, 2, 5);
      g.box(46, 41, 1, 3);
    }
    if (level >= 5) {
      for (int x : {6, 33}) {
        g.oval(x, 11, 9, 12);
        g.oval(x + 2, 14, 5, 7, false);
      }
    }
    for (int x : {9, 30}) {
      g.oval(x, 36, 9, 8);
      g.oval(x + 1, 37, 7, 5, false);
    }
    body(g);
    if (level >= 3) shawl(g);
    if (level >= 6) {
      g.oval(14, 16, 3, 2);
      g.oval(18, 14, 4, 2);
      g.oval(23, 14, 2, 1);
    }
    for (int x : {6, 38}) {
      g.box(x, 31, 1, 2);
      g.box(x + 2, 30, 1, 2);
    }
    if (pose.action == Action::Blink) {
      closedEyes(g);
    } else {
      eye(g, 10, false, face);
      eye(g, 29, true, face);
    }
    if (pose.action == Action::Talk)
      talkMouth(g, pose.frame);
    else
      mouth(g, face);
    if (level >= 1) sprout(g, level);
    if (pose.action == Action::Listen) listenMarks(g);
    if (pose.action == Action::Think) thinkDots(g);
  }

  // The dome above the feet (S8's head target: 40x32 cells from cell (4, 5)).
  ArtRect patArea(const ArtRect& drawn) const override {
    const int scale = std::min(drawn.w, drawn.h) / kCells;
    const int left = drawn.x + (drawn.w - kCells * scale) / 2, top = drawn.y + (drawn.h - kCells * scale) / 2;
    return {left + 4 * scale, top + 5 * scale, 40 * scale, 32 * scale};
  }
};
}  // namespace

const PetArt& dangoArt() {
  static const DangoArt art;
  return art;
}

}  // namespace pet
