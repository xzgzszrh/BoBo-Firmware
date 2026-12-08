#include "CapsuleRecorder.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/mem.h>
#include <esp_random.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "CapsuleQueue.h"
#include "OpusCodec.h"
#include "PlaybackFocus.h"
#include "PsramTask.h"
#include "VoiceAssistant.h"
#include "VoiceAudio.h"
#include <bobo/time.h>
namespace voice::capsule {
namespace {

constexpr size_t kFrameSamples = VoiceAudio::kSampleRate / 1000 * kFrameMs;
constexpr int kBitrate = 16000;
constexpr size_t kHeaderBytes = 12;
// Packets are staged in PSRAM and reach the card in ~3.5 KB writes: a record
// is a u16 length plus at most kMaxPacket bytes, so the stage never overflows.
// BoBoLite (no PSRAM, the stage is internal RAM): ~1.5 KB writes, about one
// every 0.8 s at 16 kbit/s.
#if defined(BOBO_LITE) && BOBO_LITE
constexpr size_t kStageBytes = 2048;
#else
constexpr size_t kStageBytes = 4096;
#endif
constexpr size_t kMaxPacket = 480;
constexpr size_t kFlushAt = kStageBytes - 2 - kMaxPacket;
// Capture starts this long after Ready: the buzz confirming the hold is still
// ringing in the microphone.
constexpr uint32_t kSettleMs = 120;
#if defined(BOBO_LITE) && BOBO_LITE
// BoBoLite (E39P1, no PSRAM): every buffer of a recording is internal RAM -
// the Opus encoder (~19.7 KB) and its pseudo-stack (20 KB, OpusCodec.cpp), the
// mic queue (10 KB) and capture task (4 KB + 1.3 KB of frames, VoiceAudio), the
// ADC's DMA (~6.6 KB, bobo::audio), the stage and a frame (2.7 KB): ~65 KB, and
// this task's 16 KB stack until it runs. The floor leaves ~11 KB beside them
// for the card, the system and the UI; the block fits the largest piece.
constexpr size_t kMinInternalFree = 76 * 1024;
constexpr size_t kMinInternalBlock = 21 * 1024;
constexpr size_t kTaskStackBytes = 16 * 1024;
#else
// Same internal-RAM floor as a voice chat (VoiceAssistant.cpp): I2S DMA and the
// audio task control blocks come from there.
constexpr size_t kMinInternalFree = 28 * 1024;
constexpr size_t kMinInternalBlock = 8 * 1024;
constexpr size_t kTaskStackBytes = 0;  // in PSRAM
#endif
constexpr size_t kPathBytes = 96;

struct Recorder {
  PsramTask task{16 * 1024};
  // Recording task only; closed before the rename (DESTRUCTOR_CLOSES_FILE does
  // not apply to a member).
  bobo::storage::File file;
  std::atomic<bool> busy{false};
  std::atomic<bool> stopRequested{false};
  // Set by the task, handed to the upload queue by service(): the task never
  // calls into the queue.
  std::atomic<bool> kickPending{false};
  std::atomic<Status> status{Status::Idle};
  std::atomic<Blocker> failure{Blocker::None};
  bool prewarmed = false;  // main task
  bool inheritedPrewarm = false;  // published to the worker at launch, immutable until idle
  uint64_t startedAtMs = 0;
  uint32_t id = 0;
  // Where it goes (kDir, or a 瞬间's folder) and whether the queue takes it; set
  // before the task starts.
  char dir[kPathBytes] = {};
  bool queue = true;
  // The capsule the recording adds to ("" for a new one); only in the final name.
  char ref[kRefLen + 1] = {};
  char partPath[kPathBytes] = {};
  // The last saved recording's name without directory and extension; written
  // before `status` turns Saved.
  char savedName[kPathBytes] = {};
};

Recorder& recorder() {
  static Recorder instance;
  return instance;
}

// PSRAM array freed on scope exit.
template <typename T>
class PsramArray {
 public:
  explicit PsramArray(size_t count) : data_(static_cast<T*>(bobo::mem::alloc(count * sizeof(T), bobo::mem::Psram))) {}
  ~PsramArray() { bobo::mem::free(data_); }
  PsramArray(const PsramArray&) = delete;
  PsramArray& operator=(const PsramArray&) = delete;
  T* get() const { return data_; }
  explicit operator bool() const { return data_ != nullptr; }

 private:
  T* data_;
};

// `extra`: internal RAM still to be taken before the recording runs (BoBoLite:
// the recording task's stack).
bool enoughInternalRam(const size_t extra = 0) {
  return bobo::mem::free_size(bobo::mem::Internal) >= kMinInternalFree + extra &&
         bobo::mem::largest_free_block(bobo::mem::Internal) >= kMinInternalBlock;
}

void putLe(uint8_t* out, const uint32_t value, const size_t bytes) {
  for (size_t i = 0; i < bytes; ++i) out[i] = static_cast<uint8_t>(value >> (8 * i));
}

// Decimal digits of a 64-bit value; printf may lack 64-bit support (newlib nano).
void formatU64(char* out, uint64_t value) {
  char digits[21];
  size_t n = 0;
  do {
    digits[n++] = static_cast<char>('0' + value % 10);
    value /= 10;
  } while (value);
  for (size_t i = 0; i < n; ++i) out[i] = digits[n - 1 - i];
  out[n] = 0;
}

// "<dir>/<startedAtMs>-<id>.part" while recording, then
// "<dir>/<startedAtMs>-<durationMs>-<id>.bcap" ("...-<id>@<ref>.bcap" adding to a capsule).
void capsulePath(char* out, const size_t cap, const char* dir, const uint64_t startedAtMs, const bool part,
                 const uint32_t durationMs, const uint32_t id, const char* ref = "") {
  char stamp[21];
  formatU64(stamp, startedAtMs);
  if (part) {
    snprintf(out, cap, "%s/%s-%08lx.part", dir, stamp, static_cast<unsigned long>(id));
  } else {
    const char mark[2] = {ref[0] ? kRefMark : '\0', '\0'};
    snprintf(out, cap, "%s/%s-%lu-%08lx%s%s.bcap", dir, stamp, static_cast<unsigned long>(durationMs),
             static_cast<unsigned long>(id), mark, ref);
  }
}

Status failWith(Recorder& r, const Blocker why) {
  r.failure = why;
  return Status::Failed;
}

// The whole recording, on the recording task. All buffers are taken up front;
// the capture loop itself allocates nothing.
Status record(Recorder& r) {
  // A failed allocation/open (or an immediate stop) must return an inherited
  // key prewarm, but must not end some other client's legacy PCM session.
  struct MicLease {
    bool owned;
    void release() {
      if (owned) voiceAudio().end();
      owned = false;
    }
    ~MicLease() { release(); }
  } mic{r.inheritedPrewarm};
  if (r.stopRequested) return Status::TooShort;
  // Checked again on the task: an upload waiting for its reply still holds its
  // TLS buffers (cancelUpload() only stops it between body chunks).
  if (!enoughInternalRam()) {
    LOG_ERR("CAPSULE", "not enough internal RAM to record");
    return failWith(r, Blocker::LowMemory);
  }
  PsramArray<int16_t> pcm(kFrameSamples);
  PsramArray<uint8_t> stage(kStageBytes);
  OpusEnc encoder;
  if (!pcm || !stage || !encoder.begin(VoiceAudio::kSampleRate) || !encoder.setBitrate(kBitrate)) {
    LOG_ERR("CAPSULE", "OOM: encoder");
    return failWith(r, Blocker::LowMemory);
  }
  // Same pattern as the 系统播放 picker (INT 2.6): when the folder cannot be made, r.file was never
  // opened (default-constructed on the first recording after boot) and HalFile::close() would assert.
  if (!bobo::storage::ensureDirectoryExists(r.dir)) {
    LOG_ERR("CAPSULE", "cannot create %s", r.partPath);
    return failWith(r, Blocker::NoStorage);
  }
  if (!bobo::storage::openFileForWrite("CAPSULE", r.partPath, r.file)) {
    LOG_ERR("CAPSULE", "cannot create %s", r.partPath);
    r.file.close();  // a failed open still hands back a (closed) handle
    return failWith(r, Blocker::NoStorage);
  }

  auto& audio = voiceAudio();
  bool ok = audio.begin(VoiceAudio::Purpose::Chat);
  mic.owned = ok;  // begin() unwinds its own partial initialization on failure.
  if (!ok) LOG_ERR("CAPSULE", "audio did not start");
  uint8_t* const buf = stage.get();
  memcpy(buf, "BCP1", 4);
  putLe(buf + 4, VoiceAudio::kSampleRate, 4);
  putLe(buf + 8, 1, 2);
  putLe(buf + 10, kFrameMs, 2);
  size_t used = kHeaderBytes;
  uint32_t frames = 0;
  if (ok && !r.stopRequested) {
    r.status = Status::Ready;
    bobo::time::delay(kSettleMs);
  }
  if (ok && !r.stopRequested) {
    audio.flushMic();
    audio.setCapture(true);
    r.status = Status::Recording;
    LOG_INF("CAPSULE", "recording %s", r.partPath);
  }
  size_t have = 0;
  while (ok && frames < kMaxMs / kFrameMs) {
    // After stop() only what the mic already queued is encoded.
    const bool stopping = r.stopRequested;
    if (stopping) audio.setCapture(false);
    const size_t got = audio.readMic(pcm.get() + have, kFrameSamples - have, stopping ? 0 : 100);
    if (got == 0) {
      if (stopping) break;
      continue;
    }
    have += got;
    if (have < kFrameSamples) continue;
    have = 0;
    const int bytes = encoder.encode(pcm.get(), kFrameSamples, buf + used + 2, kMaxPacket);
    if (bytes <= 0) {
      LOG_ERR("CAPSULE", "opus_encode: %d", bytes);
      ok = false;
      break;
    }
    putLe(buf + used, static_cast<uint32_t>(bytes), 2);
    used += 2 + static_cast<size_t>(bytes);
    ++frames;
    if (used > kFlushAt) {
      ok = r.file.write(buf, used) == used;
      used = 0;
    }
  }
  r.status = Status::Saving;
  if (mic.owned) audio.setCapture(false);
  mic.release();  // before the SD tail; the worker must not end audio again after this

  if (ok && used) ok = r.file.write(buf, used) == used;
  r.file.close();
  const uint32_t durationMs = frames * kFrameMs;
  if (!ok) {
    LOG_ERR("CAPSULE", "recording failed after %lu ms", static_cast<unsigned long>(durationMs));
    bobo::storage::remove(r.partPath);
    return failWith(r, Blocker::Failed);
  }
  if (durationMs < kMinMs) {
    bobo::storage::remove(r.partPath);
    return Status::TooShort;
  }
  char finalPath[kPathBytes];
  capsulePath(finalPath, sizeof(finalPath), r.dir, r.startedAtMs, false, durationMs, r.id, r.ref);
  if (!bobo::storage::rename(r.partPath, finalPath)) {
    LOG_ERR("CAPSULE", "rename to %s failed", finalPath);
    bobo::storage::remove(r.partPath);
    return failWith(r, Blocker::NoStorage);
  }
  LOG_INF("CAPSULE", "saved %s", finalPath);
  const char* name = strrchr(finalPath, '/');
  snprintf(r.savedName, sizeof(r.savedName), "%.*s", static_cast<int>(strlen(name + 1) - strlen(".bcap")), name + 1);
  r.kickPending = r.queue;  // a 瞬间's narration stays where it is
  return Status::Saved;
}

void taskEntry(void*) {
  Recorder& r = recorder();
  const Status result = record(r);
  r.status = result;
  r.busy = false;
  PsramTask::finish();
}

}  // namespace

bool supported() { return VoiceAudio::hasMic(); }

namespace {

// The queue's limit applies only to a recording that goes there.
Blocker blockerFor(const bool queue) {
  if (!supported()) return Blocker::Unsupported;
  if (busy() || assistant().running()) return Blocker::MicBusy;
  if (!bobo::storage::ready()) return Blocker::NoStorage;
  if (queue && pendingCount() >= kMaxPending) return Blocker::QueueFull;
  if (!enoughInternalRam(kTaskStackBytes)) return Blocker::LowMemory;
  return Blocker::None;
}

}  // namespace

Blocker blocker() { return blockerFor(true); }

void prewarm() {
  Recorder& r = recorder();
  if (!supported() || r.busy || assistant().running() || !playbackFocus::acquire()) return;
  r.prewarmed = voiceAudio().prepare(VoiceAudio::Purpose::Chat);
}

bool holdsAudio() { return recorder().prewarmed || busy(); }

void handPrewarmToChat() { recorder().prewarmed = false; }

void cancelPrewarm() {
  Recorder& r = recorder();
  if (!r.prewarmed) return;
  r.prewarmed = false;
  // A recording or a chat that took the module over ends it itself.
  if (r.busy || assistant().running()) return;
  voiceAudio().end();
}

namespace {

Blocker startIn(const char* dir, const bool queue, const int64_t startedAtUnixMs, const char* ref) {
  Recorder& r = recorder();
  if (!supported()) return Blocker::Unsupported;
  if (!playbackFocus::acquire()) return Blocker::MicBusy;
  const Blocker why = blockerFor(queue);
  if (why != Blocker::None) {
    cancelPrewarm();
    return why;
  }
  snprintf(r.dir, sizeof(r.dir), "%s", dir);
  r.queue = queue;
  // Only an upload-queue recording adds to a capsule.
  snprintf(r.ref, sizeof(r.ref), "%s", queue && isCapsuleRef(ref) ? ref : "");
  r.startedAtMs = startedAtUnixMs > 0 ? static_cast<uint64_t>(startedAtUnixMs) : 0;
  r.id = esp_random();
  capsulePath(r.partPath, sizeof(r.partPath), r.dir, r.startedAtMs, true, 0, r.id);
  r.stopRequested = false;
  r.failure = Blocker::None;
  r.status = Status::Starting;
  r.inheritedPrewarm = r.prewarmed;
  r.busy = true;
  // Same slot as the voice chat task, which never runs at the same time.
  if (!r.task.start(&taskEntry, "capsule_rec", nullptr, 5, bobo::os::Core::Background)) {
    LOG_ERR("CAPSULE", "recording task did not start");
    r.busy = false;
    r.failure = Blocker::LowMemory;
    r.status = Status::Failed;
    cancelPrewarm();
    return Blocker::LowMemory;
  }
  r.prewarmed = false;  // the task owns the module now
  return Blocker::None;
}

}  // namespace

Blocker start(const int64_t startedAtUnixMs, const char* ref) { return startIn(kDir, true, startedAtUnixMs, ref); }

Blocker startInto(const char* dir, const int64_t startedAtUnixMs) {
  return startIn(dir, false, startedAtUnixMs, nullptr);
}

void stop() {
  Recorder& r = recorder();
  if (r.busy) r.stopRequested = true;
}

bool busy() { return recorder().busy; }

Status status() { return recorder().status; }

Blocker failure() { return recorder().failure; }

const char* savedName() { return recorder().savedName; }

bool waitIdle(const uint32_t timeoutMs) {
  const uint32_t startedAt = bobo::time::millis();
  while (busy()) {
    if (bobo::time::millis() - startedAt >= timeoutMs) return false;
    bobo::time::delay(10);
  }
  return true;
}

void service() {
  Recorder& r = recorder();
  // BoBoLite: the recording task's stack is internal RAM; it goes back once the
  // run is over (a no-op elsewhere).
  if (!r.busy) r.task.release();
  if (r.kickPending.exchange(false)) kick();
}

}  // namespace voice::capsule
