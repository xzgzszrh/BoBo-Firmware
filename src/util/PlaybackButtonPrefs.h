#pragma once

// Loop-task only. The playback executor already applied the volume to its route's setting.
namespace playbackButtonPrefs {
void changed();
void tick();
// Bypass the quiet period before losing the filesystem. A clean flush does no I/O.
bool flush();
}  // namespace playbackButtonPrefs
