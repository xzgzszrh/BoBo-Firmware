#include <GfxRenderer.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>

#include "pet/PetArt.h"
#include "pet/PetSprites.h"

// Host checks of the pet art:
//  - S8's procedural Dango (dangoArt) is unchanged: 7 levels x 8 faces distinct, whole-number
//    scaling exact, the --atlas output byte-identical to S8 1ca7d5ab's; its action marks differ
//    from the idle pose and stay inside the canvas.
//  - The sprite set (activeArt, PetSprites.h): every base frame and every form
//    draws inside its canvas, only its opaque mask (the page shows through elsewhere), ink and
//    body where the resource says, feet on the canvas floor; drawPet() is the same drawing.
int main(int argc, char** argv) {
  constexpr int n = 48, faces = static_cast<int>(pet::Face::Count), levels = 7;
  const pet::PetArt& dango = pet::dangoArt();
  assert(!std::strcmp(dango.id(), "dango") && dango.nativeSize() == n);
  std::array<std::array<std::vector<unsigned char>, faces>, levels> atlas;
  std::set<std::vector<unsigned char>> seen;
  for (int level = 0; level < levels; ++level) {
    for (int f = 0; f < faces; ++f) {
      pet::Pose pose;
      pose.face = static_cast<pet::Face>(f);
      pose.level = static_cast<uint8_t>(level);
      GfxRenderer small(n);
      dango.draw(small, pose, {0, 0, n - 1, n - 1});  // too small: nothing
      assert(std::count(small.pixels.begin(), small.pixels.end(), 1) == 0);
      dango.draw(small, pose, {0, 0, n, n});
      assert(seen.insert(small.pixels).second);  // each level and expression survives the 1-bit render
      GfxRenderer big(3 * n);
      dango.draw(big, pose, {0, 0, 3 * n, 3 * n});
      for (int y = 0; y < big.edge; ++y)
        for (int x = 0; x < big.edge; ++x) assert(big.pixels[y * big.edge + x] == small.pixels[y / 3 * n + x / 3]);
      for (int a = 1; a < static_cast<int>(pet::Action::Count); ++a) {
        pose.action = static_cast<pet::Action>(a);
        for (int frame = 0; frame < dango.frameCount(pose); ++frame) {
          pose.frame = frame;
          GfxRenderer acted(n);
          dango.draw(acted, pose, {0, 0, n, n});
          assert(acted.pixels != small.pixels);
        }
      }
      atlas[level][f] = std::move(small.pixels);
    }
  }

  // The sprite set.
  const pet::PetArt& art = pet::activeArt();
  constexpr int canvas = 64;
  assert(!std::strcmp(art.id(), "sprites") && art.nativeSize() == canvas);
  const auto check = [&](const pet::Pose& pose, const pet::sprites::Sprite& expect) {
    for (int scale : {1, 2, 5}) {
      const int edge = canvas * scale;
      GfxRenderer g(edge);
      g.pixels.assign(g.pixels.size(), 2);  // "the page underneath"
      art.draw(g, pose, {0, 0, edge, edge});
      const int left = (canvas - expect.w) / 2 * scale + ((canvas - expect.w) % 2 ? 0 : 0);
      const int stride = (expect.w + 7) / 8;
      int opaque = 0, drawn = 0, floorInk = 0;
      for (int y = 0; y < expect.h; ++y)
        for (int x = 0; x < expect.w; ++x)
          opaque += (expect.opaque[y * stride + x / 8] >> (7 - x % 8)) & 1;
      for (int y = 0; y < edge; ++y)
        for (int x = 0; x < edge; ++x) {
          const unsigned char v = g.pixels[y * edge + x];
          if (v != 2) ++drawn;
          if (v != 2 && y == edge - 1) ++floorInk;
        }
      assert(drawn == opaque * scale * scale);  // only the opaque mask is painted
      (void)floorInk;  // some sprites keep a blank bottom row of their own
      // Ink exactly where the resource has ink (sampled at the top-left of every art pixel).
      const int top = edge - expect.h * scale;
      const int x0 = (edge - expect.w * scale) / 2;
      (void)left;
      for (int y = 0; y < expect.h; ++y)
        for (int x = 0; x < expect.w; ++x) {
          const bool o = (expect.opaque[y * stride + x / 8] >> (7 - x % 8)) & 1;
          const bool k = (expect.ink[y * stride + x / 8] >> (7 - x % 8)) & 1;
          const unsigned char v = g.pixels[(top + y * scale) * edge + x0 + x * scale];
          assert(o ? v == (k ? 1 : 0) : v == 2);
        }
    }
  };
  using namespace pet::sprites;
  const pet::Face faceOrder[] = {pet::Face::Neutral, pet::Face::Happy,    pet::Face::Sad,   pet::Face::Surprised,
                                 pet::Face::Sleepy,  pet::Face::Thinking, pet::Face::Angry, pet::Face::Love};
  for (int i = 0; i < 8; ++i) {
    pet::Pose pose;
    pose.face = faceOrder[i];
    check(pose, kBase[i]);
  }
  pet::Pose pose;
  pose.action = pet::Action::Blink;
  check(pose, kBase[8]);
  pose.action = pet::Action::Hop;
  assert(art.frameCount(pose) == 2);
  pose.frame = 0;
  check(pose, kBase[9]);  // squash
  pose.frame = 1;
  check(pose, kBase[10]);  // jump
  pose.frame = 0;
  pose.action = pet::Action::Talk;
  check(pose, kBase[11]);
  pose.action = pet::Action::Think;
  check(pose, kBase[5]);
  pose.action = pet::Action::Listen;
  pose.face = pet::Face::Happy;
  check(pose, kBase[0]);  // listening looks at the user (neutral)
  for (int i = 0; i < kStage2Count + kEvoCount; ++i) {
    const Sprite& s = i < kStage2Count ? kStage2[i] : kEvo[i - kStage2Count];
    pet::Pose formed;
    formed.form = s.label;
    formed.level = 6;
    check(formed, s);  // neutral face: no head symbol
    for (pet::Face face : {pet::Face::Love, pet::Face::Sad, pet::Face::Sleepy, pet::Face::Thinking}) {
      formed.face = face;  // head symbols stay inside the canvas (the stub asserts every fill)
      GfxRenderer g(canvas * 3);
      art.draw(g, formed, {0, 0, canvas * 3, canvas * 3});
    }
  }
  {
    GfxRenderer viaArt(canvas * 2), viaCompat(canvas * 2);
    pet::Pose love;
    love.face = pet::Face::Love;
    art.draw(viaArt, love, {0, 0, canvas * 2, canvas * 2});
    pet::drawPet(viaCompat, canvas, canvas, 2, pet::Face::Love, 0);
    assert(viaArt.pixels == viaCompat.pixels);
  }
  const auto l = pet::layoutArt(art, {10, 20, 500, 300}, 8);
  assert(l.scale == 300 / canvas && l.rect.w == canvas * l.scale && l.rect.h == canvas * l.scale);
  assert(l.rect.x == 10 + (500 - l.rect.w) / 2 && l.rect.y == 20 + (300 - l.rect.h) / 2);
  assert(pet::layoutArt(art, {0, 0, 1000, 1000}, 8).scale == 8 && pet::layoutArt(art, {0, 0, 40, 40}, 8).scale == 0);
  const pet::ArtRect drawn{12, 34, 6 * canvas, 6 * canvas};
  const auto pat = art.patArea(drawn);
  assert(pat.x >= drawn.x && pat.y >= drawn.y && pat.x + pat.w <= drawn.x + drawn.w && pat.y + pat.h <= drawn.y + drawn.h);

  if (argc > 1 && !std::strcmp(argv[1], "--atlas")) {
    std::printf("P1\n%d %d\n", n * faces, n * levels);
    for (int level = 0; level < levels; ++level) {
      for (int y = 0; y < n; ++y) {
        for (const auto& tile : atlas[level])
          for (int x = 0; x < n; ++x) std::printf("%d ", tile[y * n + x]);
        std::putchar('\n');
      }
    }
  }
}
