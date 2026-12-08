#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

// 闪念胶囊: holding the AI key records one short voice note to the SD card,
// where the upload queue (CapsuleQueue.h) picks it up. The recording runs on
// its own PSRAM-stack task: Opus 16 kHz mono, written as
//   "BCP1" u32 sampleRate, u16 channels, u16 frameMs   (little endian)
//   then per 20 ms frame: u16 packetBytes, packet
// to <kDir>/<startedAtMs>-<id>.part, renamed when done to
// <kDir>/<startedAtMs>-<durationMs>-<id>.bcap (id: 8 hex digits).
// startedAtMs is the capsule's time: the trusted wall clock when the hold was
// recognised (second resolution, 0 when unknown). durationMs is the captured
// audio, which starts once the microphone is live (~0.3 s after that).
// A recording made while a capsule is on screen (Activity::capsuleRef(): a 胶囊仓
// capsule, BoBo's conversation on an item) adds to that capsule: it is saved as
// <kDir>/<startedAtMs>-<durationMs>-<id>@<ref>.bcap, ref being the capsule's
// capture or item id, and goes up with X-Capture-Ref: <ref> (BoBoCloud.h); the
// cloud appends the words to that capsule's conversation (an unknown ref makes a
// new capsule). The ref is in the name so it survives the offline queue; names
// without it (all older ones) are new capsules.
namespace voice::capsule {

inline constexpr char kRefMark = '@';
inline constexpr size_t kRefLen = 36;
// A capsule ref is a UUID (8-4-4-4-12 hex digits); nothing else is ever put in a name.
inline bool isCapsuleRef(const char* s) {
  if (!s || strlen(s) != kRefLen) return false;
  for (size_t i = 0; i < kRefLen; ++i)
    if ((i == 8 || i == 13 || i == 18 || i == 23) ? s[i] != '-' : !isxdigit(static_cast<unsigned char>(s[i])))
      return false;
  return true;
}
// The ref a recording's file name (or path) carries, copied to `out`; "" and false for a new capsule.
inline bool refOfName(const char* name, char (&out)[kRefLen + 1]) {
  out[0] = 0;
  const char* mark = name ? strrchr(name, kRefMark) : nullptr;
  if (!mark || strlen(mark) != 1 + kRefLen + 5 || strcmp(mark + 1 + kRefLen, ".bcap") != 0) return false;
  memcpy(out, mark + 1, kRefLen);
  out[kRefLen] = 0;
  if (isCapsuleRef(out)) return true;
  out[0] = 0;
  return false;
}

inline constexpr uint32_t kHoldMs = 500;  // AI key hold that starts a recording
// AI key hold after which the audio module is woken (prewarm); a tap never wakes it.
inline constexpr uint32_t kPrewarmMs = 150;
inline constexpr uint32_t kMaxMs = 60000;  // a recording stops itself here
inline constexpr uint32_t kMinMs = 1000;   // shorter recordings are deleted
inline constexpr uint32_t kFrameMs = 20;   // audio per Opus packet

// Why a recording cannot start (or why the last one failed).
enum class Blocker : uint8_t { None, Unsupported, MicBusy, LowMemory, NoStorage, QueueFull, Failed };

enum class Status : uint8_t {
  Idle,       // nothing recorded since boot
  Starting,   // waking the audio module
  Ready,      // microphone live: the page buzzes, capture starts ~120 ms later
  Recording,  // capturing
  Saving,     // draining the mic and closing the file
  Saved,
  TooShort,  // under kMinMs: deleted
  Failed,    // see failure()
};

// The board has the microphone the recorder needs.
bool supported();
Blocker blocker();
inline bool canStart() { return blocker() == Blocker::None; }

// Wakes the audio module while the key is still deciding between a tap and a
// hold (never blocks). A voice chat opened by the tap reuses it.
void prewarm();
// Undoes prewarm() unless a recording or a voice chat owns the module.
void cancelPrewarm();
// Main-task media arbitration. On successful chat launch its worker now owns teardown.
bool holdsAudio();
void handPrewarmToChat();

// Main task only. startedAtUnixMs is the trusted wall clock (0 when unknown);
// ref: the capsule on screen the recording adds to (isCapsuleRef; anything else,
// or nullptr, records a new capsule). None once the recording task runs;
// otherwise why it could not start (a recording already running is left alone).
Blocker start(int64_t startedAtUnixMs, const char* ref = nullptr);
// 瞬间's narration (moments/MomentStore.h): the same recording, saved in `dir`
// instead of the upload queue. Nothing is queued and the queue's limit does not
// apply; savedName() names it there.
Blocker startInto(const char* dir, int64_t startedAtUnixMs);
// Never blocks: the recording task drains, saves and releases the audio itself.
void stop();
bool busy();
Status status();
Blocker failure();
// The last saved recording's file name without its directory and ".bcap" ("" before the first save;
// "...@<ref>" when it adds to a capsule).
const char* savedName();
// Blocks until the recording task is done; false on timeout.
bool waitIdle(uint32_t timeoutMs);
// Main loop, every frame: hands finished recordings to the upload queue.
void service();

}  // namespace voice::capsule
