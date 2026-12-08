#pragma once

#include <cstddef>
#include <cstdlib>
#include <string_view>

#include "ServiceTypes.h"

namespace bobo::svc {

using MediaRef = uint32_t;        // Opaque, stable system media grant, not an ELF file handle.
using PlaybackId = uint32_t;      // Positive session ticket; never reused by this instance.
enum class MediaKind : uint8_t { Sd, Https };
enum class PlaybackRoute : uint8_t { None, Speaker, Headset };
enum class PlaybackPhase : uint8_t { Idle, Playing, Paused, Interrupted };

struct PlaybackSnapshot {
  PlaybackId session = 0;
  PlaybackPhase phase = PlaybackPhase::Idle;
  PlaybackRoute route = PlaybackRoute::None;  // Actual output, never a board capability guess.
  uint16_t index = 0, count = 0;
};

struct PlaybackMedia {
  MediaKind kind = MediaKind::Sd;
  std::string_view locator;           // Host-canonical SD path or HTTPS URL; not returned to apps.
  std::string_view allowedHttpsHost;  // From separate stream grant + host policy, NOT parsed from caller input.
  MediaRef ref = 0;                   // Checked system ref for the local file stamp.
};

// Check before the very first filesystem access, as well as before each decoder open.
Result validatePlaybackMedia(const PlaybackMedia& media);

class PlaybackCatalog {
 public:
  // System registry: check owner, current grant, and regular media file/stream identity. IDs are not recycled
  // while queued; their authority and storage do not depend on the app remaining loaded. Borrowed views
  // are stable until the next lookup. A missing, expired or revoked entry MUST fail; never resolve by path alone.
  virtual Result resolve(OwnerId owner, MediaRef ref, PlaybackMedia& out) = 0;
  virtual ~PlaybackCatalog() = default;
};

class PlaybackOutput {
 public:
  // System decoder/sink only. Consume views synchronously, acquire the actual route and open the checked
  // resource before Ok. Failure leaves no output. Verify media at open, enforce TLS/address policy, no redirects.
  virtual Result start(const PlaybackMedia& media, uint32_t positionMs, uint32_t run, PlaybackRoute& actual) = 0;
  // Quiesce our decoder and release only our output. Return the audible bookmark, not the read-ahead cursor.
  virtual uint32_t release() = 0;
  virtual ~PlaybackOutput() = default;
};

enum class PlaybackCommand : uint8_t { Pause, Resume, Stop, Select };

// One instance belongs to the host for the system lifetime. Serialize ALL calls (including snapshot, focus and
// output completion) on one system executor. Ports must not re-enter. No VM, app task, or callback retained.
class PlaybackService {
 public:
  static constexpr size_t kMaxTracks = 16384;
  explicit PlaybackService(PlaybackCatalog& catalog, PlaybackOutput* output = nullptr,
                           void* (*alloc)(size_t) = std::malloc, void (*dealloc)(void*) = std::free)
      : catalog_(catalog), output_(output), alloc_(alloc), dealloc_(dealloc) {}
  ~PlaybackService();
  PlaybackService(const PlaybackService&) = delete;
  PlaybackService& operator=(const PlaybackService&) = delete;

  // App-facing adapters inject a live unique OwnerId + check playback.control on EVERY call.
  Result play(OwnerId owner, const MediaRef* refs, size_t count, PlaybackId& id, size_t first = 0,
              uint32_t positionMs = 0);
  Result query(OwnerId owner, PlaybackId id, PlaybackSnapshot& out) const;
  Result control(OwnerId owner, PlaybackId id, PlaybackCommand cmd, size_t index = 0);
  void ownerExited(OwnerId owner);  // Host teardown, not an app stop callback. Doesn't stop playback.

  // Trusted control center/system endpoints; never export to applications (even with owner=0).
  // Logout, uninstall or grant withdrawal. Accepts detached sessions too. Match the recorded pair so a
  // delayed policy notification cannot stop a replacement session. Invalidate catalog grants BEFORE calling.
  Result revoke(OwnerId owner, PlaybackId expected);
  PlaybackSnapshot nowPlaying() const { return state_; }
  OwnerId owner() const { return owner_; }
  bool detached() const { return detached_; }
  MediaRef currentRef() const { return state_.session ? queue_[state_.index] : 0; }
  bool queued(MediaRef ref) const;
  uint32_t parkedPositionMs() const { return positionMs_; }
  Result systemControl(PlaybackId id, PlaybackCommand cmd, size_t index = 0);
  // Current aggregate focus levels, not queued begin/end edges. Set before prepare, clear AFTER audio teardown.
  Result setVoiceUse(bool assistant, bool capsule);
  // Decoder EOF/error or route loss; post the run passed to start(). Late completions are harmless.
  Result outputEnded(uint32_t run, Result cause);

 private:
  Result authorize(OwnerId owner, PlaybackId id) const;
  Result resolve(MediaRef ref, PlaybackMedia& media) const;
  Result startCurrent();
  Result startChecked(const PlaybackMedia& media);
  void park(PlaybackPhase phase);
  void clearSession();

  PlaybackCatalog& catalog_;
  PlaybackOutput* const output_;
  void* (*const alloc_)(size_t);
  void (*const dealloc_)(void*);
  MediaRef* queue_ = nullptr;
  PlaybackSnapshot state_{};
  OwnerId owner_ = 0;
  uint32_t positionMs_ = 0, run_ = 0, serial_ = 0;
  bool detached_ = false, voiceBusy_ = false;
};

}  // namespace bobo::svc
