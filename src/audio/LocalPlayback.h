#pragma once

#include "services/PlaybackService.h"

// Firmware-only endpoints. Never export this header or its trusted system operations as an app ABI.
namespace bobo::audio::playback {
using namespace bobo::svc;

struct Snapshot {
  PlaybackSnapshot state{};
  uint32_t positionMs = 0;  // audible estimate, not decoder read-ahead
  uint32_t durationMs = 0;  // 0 if unknown
  char title[256]{};        // UTF-8 basename, not an SD locator
};
Snapshot snapshot();
PlaybackSnapshot state();  // RAM-only, no title copy, SD or worker rendezvous
bool backgroundPlaying();  // detached AND Playing on an acquired route
Result systemControl(PlaybackId session, PlaybackCommand cmd, size_t index = 0);
// For a command derived from a rendered UI frame: reject stale phase/selection at dispatch time.
Result systemControl(const PlaybackSnapshot& expected, PlaybackCommand cmd, size_t index = 0);
// Set both current levels before prepare; clear only after the corresponding device teardown.
Result setVoiceUse(bool assistant, bool capsule);
// Pause, close file/device, store an inert local bookmark (no grant, no auto-start).
Result saveForSleep();
// Signed percentage points; consume only during detached playing on an acquired route.
// Updates the route setting; caller debounces saving settings as for foreground volume keys.
bool backgroundVolumeKey(int deltaPercent);
// Capture when sampling the key. Zero means no detached, actually playing session.
PlaybackId backgroundSession();
bool backgroundVolumeKey(PlaybackId expected, int deltaPercent);

// Trusted picker/policy adapter ONLY, after explicit authorization of this exact local file for owner.
// 'path' is a bounded UTF-8 view, never a file handle. A prefix match is not a user grant.
Result grantLocal(OwnerId owner, std::string_view path, MediaRef& ref);
// Picker form: compare the displayed size AND FAT mtime on the very file used to mint the grant.
// A mismatch returns NotFound and leaves ref zero. A displayed mtime of zero also compares exactly.
Result grantLocal(OwnerId owner, std::string_view path, uint64_t expectedSize, uint32_t expectedMtime, MediaRef& ref);
// The app adapter checks playback.control and injects the live owner on EVERY call. No retained app data.
Result play(OwnerId owner, const MediaRef* refs, size_t count, PlaybackId& id, size_t first = 0,
            uint32_t positionMs = 0);
Result query(OwnerId owner, PlaybackId id, Snapshot& out);
Result control(OwnerId owner, PlaybackId id, PlaybackCommand cmd, size_t index = 0);
void ownerExited(OwnerId owner);
// Invalidate ALL grants for this unique owner incarnation and synchronously silence even a detached session.
void revokeOwner(OwnerId owner);
// Exact grant withdrawal: stop only if this ref belongs to the session queue.
Result revokeLocal(OwnerId owner, MediaRef ref);
// Trusted system resume UI only: requires a newly valid grant for the bookmarked resource.
Result sleepPosition(OwnerId owner, MediaRef ref, uint32_t& positionMs);
}  // namespace bobo::audio::playback
