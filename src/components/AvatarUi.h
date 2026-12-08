#pragma once

class GfxRenderer;

// The BoBo account avatar, drawn as a disc of diameter `d` with its top-left
// corner at (x, y).
namespace avatar {

// The account's own picture when the account is bound and its image is cached
// (the cloud check-in downloads it), else the default.
void draw(const GfxRenderer& renderer, int x, int y, int d);

// Head-and-shoulders outline in a 2 px ring, 1 bit (no gray).
void drawDefault(const GfxRenderer& renderer, int x, int y, int d);

}  // namespace avatar
