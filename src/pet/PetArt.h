#pragma once

#include <cstdint>

#include "PetFace.h"

class GfxRenderer;

namespace pet {

// Replaceable pet artwork.
//
// The model and state machine (PetStore: affection, cloud-confirmed level and
// form; PetFace: the current expression) never draw. Pages ask the active art to
// paint one Pose into a rectangle. New art = one PetArt subclass plus the one
// line in activeArt() (PetArt.cpp); PetStore, PetFace, PetBridge, the pages and
// the AI-event mapping stay untouched. The active art is the strict 1-bit
// sprite set (SpriteArt.cpp + generated PetSprites.h:
// 64x64 canvas, sprites standing on its floor); S8's procedural Dango
// (DangoArt.cpp, 48x48) remains as a reference implementation (dangoArt()).
//
// Rectangles are logical pixels of the current frame (plain ints: no board or
// platform types, so the same art can be drawn on any GfxRenderer port).
struct ArtRect {
  int x = 0, y = 0, w = 0, h = 0;
};

// What the pet is doing, independent of its expression (Face) and its form/level.
// Pages pick it: the pet page Idle/Blink/Hop (affection gained), the conversation
// page Listen/Think/Talk from the voice phase.
enum class Action : uint8_t { Idle, Blink, Listen, Think, Talk, Hop, Count };

struct Pose {
  Face face = Face::Neutral;
  Action action = Action::Idle;
  uint8_t level = 0;            // cloud-confirmed level 0..6 (not the locally eligible one)
  const char* form = "dango";   // cloud-assigned form id (PetEvolution.h)
  int frame = 0;                // 0 .. frameCount(pose)-1; pages step it on their own refreshes
};

class PetArt {
 public:
  // Stable identifier ("dango"), for logs and a future setting.
  virtual const char* id() const = 0;
  // Native canvas edge in logical cells; layoutArt() scales it by whole numbers.
  virtual int nativeSize() const = 0;
  // Frames of one pose (1 = still). Pages never animate on their own; an e-ink page
  // may step `frame` on refreshes it makes anyway (few frames, fast refresh).
  virtual int frameCount(const Pose&) const { return 1; }
  // Paint the pose centred in `rect` at the largest whole scale that fits (nothing when
  // it does not fit at scale 1). Ink and paper inside the silhouette only: the caller
  // clears the rect, holds the render lock and presents the frame. No allocation, no I/O.
  virtual void draw(GfxRenderer& r, const Pose& pose, const ArtRect& rect) const = 0;
  // Where a tap counts as patting the pet, for the art drawn into `drawn` (default: all of it).
  virtual ArtRect patArea(const ArtRect& drawn) const { return drawn; }
  // The pet at a given size instead of fitted into a rectangle: the pose's own drawing (not the art canvas)
  // centred on (cx, cy) - its top-left at round(c - size / 2) - at the whole `scale` (nearest neighbour), and
  // `halo` px of white around its opaque mask so page text never touches the outline (a pet standing on a page:
  // the arc quick menu). Returns the drawn box without the halo; r == nullptr only measures.
  // Same contract as draw() otherwise. Default: the art canvas centred there, a square white halo.
  virtual ArtRect drawCentered(GfxRenderer* r, const Pose& pose, float cx, float cy, int scale, int halo) const;

 protected:
  // Arts are stateless singletons that are never deleted through a PetArt pointer.
  // A trivial (non-virtual) destructor lets one be a constant in flash: no guard
  // variable, no static DRAM (3.97 internal RAM is the tight resource).
  ~PetArt() = default;
};

// The art pages draw (the sprite set); dangoArt() is S8's procedural reference art.
const PetArt& activeArt();
const PetArt& dangoArt();

// Layout: the largest whole multiple of the art's native size inside `bounds`
// (at most maxScale), centred. scale 0 = it does not fit (draw nothing).
struct ArtLayout {
  ArtRect rect;
  int scale = 0;
};
ArtLayout layoutArt(const PetArt& art, const ArtRect& bounds, int maxScale);

// Native size of the active art (the voice sheet's 1x avatar budget).
inline constexpr int kArtSize = 48;

// Compatibility with the S7 voice sheet / S8 page call: the active art, Idle, form
// "dango", centred on (cx, cy), one cell = scale x scale pixels; scale < 1 draws nothing.
void drawPet(GfxRenderer& r, int cx, int cy, int scale, Face face, uint8_t level);

}  // namespace pet
