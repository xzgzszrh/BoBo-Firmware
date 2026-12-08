#pragma once
#include <cstdint>
class GfxRenderer;

// The BoBo brand (docs/brand.md), drawn from its geometry so it is crisp at any
// size: the capsule key followed by the wordmark "BoBo" (the lockup), and the
// square mark (the app icon: a black rounded tile with the capsule and a white
// B). On the panel the capsule's top half is solid and its bottom half an
// outline; in colour the top half is the brand orange.
namespace BoBoBrand {
// The lockup with cap height `height` (the B's and the capsule's), top-left at
// (x, y); lockupWidth() is its width at that height.
int lockupWidth(int height);
void drawLockup(GfxRenderer& renderer, int x, int y, int height);
// The square mark, size x size at (x, y).
void drawLogo(GfxRenderer& renderer, int x, int y, int size);
// (The wallpapers and the rest of the brand's art: components/BrandArt.h.)
}  // namespace BoBoBrand
