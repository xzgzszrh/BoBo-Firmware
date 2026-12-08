#pragma once

namespace voice::playbackFocus {
// Both functions run on the UI task. The audio workers release asynchronously.
bool acquire();
void tick();
}  // namespace voice::playbackFocus
