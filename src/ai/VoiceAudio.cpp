#include "VoiceAudio.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <bobo/audio.h>
#include <bobo/mem.h>

#include <algorithm>
#include <cstdlib>

#include "CrossPointSettings.h"
#include "audio/BluetoothAudio.h"
#include <bobo/time.h>
// LDF anchor, never compiled: PlatformIO's library finder reads #include lines as text (also inside #if 0) and
// finds the board libraries through these two, as before bobo::audio, so the link order stays the same. The
// board's audio (I2S pins, amplifier) is in <bobo/audio.h> (ESP32: lib/bobo-hal/esp32/bobo_backend/audio.h).
#if 0
#include <MetalioEInk4Board.h>
#include <MetalioPlusBoard.h>
#endif

namespace voice {
namespace {

// The speaker amplifier (the board's, <bobo/audio.h>).
bool amplifier(bool on) { return bobo::audio::amplifier(on); }

// Link slots per frame (<bobo/audio.h>: the board's link format).
constexpr size_t kSlots = bobo::audio::kSlotsPerFrame;

constexpr size_t kFrame = 320;                                           // 20 ms
#if defined(BOBO_LITE) && BOBO_LITE
// BoBoLite (no PSRAM): the queue is internal RAM. It only has to ride out a
// stall of its reader - a capsule's card write, a chat's network hiccup - so
// 320 ms instead of 2 s (10 KB, not 64 KB); a longer stall drops mic audio.
constexpr size_t kMicQueueBytes = VoiceAudio::kSampleRate * 2 * 320 / 1000;  // 320 ms
#else
constexpr size_t kMicQueueBytes = 2 * VoiceAudio::kSampleRate * 2;       // 2 s
#endif
constexpr size_t kSpeakerQueueBytes = 32 * VoiceAudio::kSampleRate * 2;  // 32 s
constexpr uint32_t kAmpHoldMs = 400;                                     // keep the amp on across short gaps
constexpr size_t kRefQueueBytes = VoiceAudio::kSampleRate;               // 0.5 s
// The echo of loud playback saturates the mic at the vendor's scaling (see
// BargeIn.h), and a clipped echo can't be cancelled: the canceller works two
// bits lower and its output is scaled back up.
constexpr int kAecHeadroomBits = 2;
constexpr int kAecMode = -1;     // off until playback with it is fixed (3: AEC_MODE_VOIP_LOW_COST)
constexpr int kAecDelayMs = 96;  // the module plays ~0.1 s after the I2S DMA takes a sample

int16_t saturate(int32_t v) { return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : static_cast<int16_t>(v); }

// PSRAM stream buffer. Not xStreamBufferCreateWithCaps: this IDF's
// vStreamBufferDeleteWithCaps deletes stream buffers with vSemaphoreDelete,
// which frees the control block before freeing it again itself.
bobo::audio::Pipe createPsramStream(size_t bytes) {
  auto* control =
      static_cast<bobo::audio::PipeControl*>(bobo::mem::alloc(sizeof(bobo::audio::PipeControl), bobo::mem::Psram));
  // A static stream buffer holds one byte less than its storage.
  auto* storage = static_cast<uint8_t*>(bobo::mem::alloc(bytes + 1, bobo::mem::Psram));
  if (!control || !storage) {
    bobo::mem::free(control);
    bobo::mem::free(storage);
    return nullptr;
  }
  return bobo::audio::pipe_create_static(bytes + 1, 2, storage, control);
}

void deletePsramStream(bobo::audio::Pipe stream) {
  uint8_t* storage = nullptr;
  bobo::audio::PipeControl* control = nullptr;
  bobo::audio::pipe_static_buffers(stream, &storage, &control);
  bobo::audio::pipe_delete(stream);  // static: only scrubs the control block
  bobo::mem::free(control);
  bobo::mem::free(storage);
}

// Edges on `pin` over windowMs (<bobo/audio.h>; 0 without a pin). The pin is
// only read; the link claims it again in begin().
uint32_t countEdges(const int pin, const uint32_t windowMs) { return bobo::audio::countEdges(pin, windowMs); }

}  // namespace

VoiceAudio::VoiceAudio() : aecMode_(kAecMode), aecDelayMs_(kAecDelayMs) {}

bool VoiceAudio::hasSpeaker() { return bobo::audio::kHasSpeaker; }

bool VoiceAudio::hasMic() { return bobo::audio::kHasMic; }

bool VoiceAudio::supported() { return bobo::audio::kSupported; }

bool VoiceAudio::setAmplifier(const bool on) { return amplifier(on); }

uint32_t VoiceAudio::measureFrameRate(const uint32_t windowMs) {
  if (voiceAudio().active() || !windowMs) return 0;
  return static_cast<uint32_t>(uint64_t(countEdges(bobo::audio::kWordClockPin, windowMs)) * 1000 / windowMs);
}

uint32_t VoiceAudio::measureBitClock() {
  if (voiceAudio().active()) return 0;
  return countEdges(bobo::audio::kBitClockPin, 100) * 10;
}

uint32_t VoiceAudio::sampleRate() const {
  if (active_) return rate_;
  return bt::sampleRate(bt::sessionRoute(false));
}

bool VoiceAudio::prepare(const Purpose purpose) {
  const bool needSpeaker = purpose == Purpose::Playback || purpose == Purpose::SystemPlayback;
  if (needSpeaker ? !bobo::audio::kHasSpeaker : !bobo::audio::kHasMic) return false;
  const uint32_t wanted = purpose == Purpose::SystemPlayback ? 2 : 1;
  uint32_t idle = 0;
  if (!lease_.compare_exchange_strong(idle, wanted) && idle != wanted) return false;
  if (active_ || prepared_) return true;
  // The Bluetooth service owns the module's UART and mode: for the device
  // speaker it starts the switch to mode 1 now (the module clocks I2S there).
  bt::prepareSession(purpose == Purpose::Chat);
  prepared_ = true;
  return true;
}

bool VoiceAudio::begin(const Purpose purpose) {
  if (!prepare(purpose)) return false;
  if (active_) return true;
  // Mode 1 (device speaker), or a connected headset's music or call link.
  const bt::Route route = bt::startSession(purpose == Purpose::Chat);
  route_ = static_cast<uint8_t>(route);
  rate_ = purpose == Purpose::SystemPlayback && bobo::audio::kMediaRate ? bobo::audio::kMediaRate : bt::sampleRate(route);
  // Speaker and headset keep their own volume.
  volume_ = std::min<uint8_t>(route_ ? SETTINGS.headsetVolume : SETTINGS.speakerVolume, 100);

  // System playback has one bounded feeder (250 ms lead) and never captures mic audio.
  // Mic-only boards (kHasMic && !kHasSpeaker, e.g. JianShu Y1) open a record-only link and skip the
  // speaker queue and TX task completely.
  const bool media = purpose == Purpose::SystemPlayback;
  const bool hasSpeaker = bobo::audio::kHasSpeaker;
  const bool hasMic = bobo::audio::kHasMic;
  if (hasMic) mic_ = createPsramStream(media ? kFrame * sizeof(int16_t) : kMicQueueBytes);
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // 5 MB of PSRAM, fragmented by the reader's caches: the 32 s queue (one 1 MB block) failed with 2.7 MB free in
  // blocks of at most 0.97 MB. Chat writers loop on a full queue (writeSpeaker 200 ms), so 8 s is backpressure only;
  // playback feeders (ElfHostAudio.cpp keeps 250 ms queued) take 0.5 s. (Was a build-time patch.)
  if (hasSpeaker)
    speaker_ = createPsramStream(purpose == Purpose::Chat ? 8 * rate_ * sizeof(int16_t) : rate_ * sizeof(int16_t) / 2);
#else
  if (hasSpeaker) speaker_ = createPsramStream(media ? rate_ * sizeof(int16_t) / 2 : kSpeakerQueueBytes);
#endif
  if ((hasMic && !mic_) || (hasSpeaker && !speaker_)) {
    LOG_ERR("VOICE", "OOM: audio queues");
    end(purpose);
    return false;
  }
  // The echo canceller is tuned to the device speaker's echo.
  if (hasSpeaker && hasMic && purpose != Purpose::SystemPlayback && aecMode_ >= 0 && route == bt::Route::Local) {
    ref_ = createPsramStream(kRefQueueBytes);
    if (ref_ && !aec_.begin(kSampleRate, aecMode_)) {
      deletePsramStream(ref_);
      ref_ = nullptr;
    }
  }
  if (ref_) {
    // The echo reaches the mic this long after a sample enters the I2S DMA:
    // hold the reference back by as much, minus a little so it still leads.
    const int16_t silence[kFrame] = {};
    for (size_t left = kSampleRate * aecDelayMs_ / 1000; left;) {
      const size_t n = std::min(left, kFrame);
      bobo::audio::pipe_send(ref_, silence, n * sizeof(int16_t), 0);
      left -= n;
    }
  }

  // The link at this session's rate, for its route (the backend logs which
  // step failed).
  const auto linkRoute = route == bt::Route::Local ? bobo::audio::Route::Speaker : bobo::audio::Route::Bluetooth;
  const auto direction = !hasSpeaker ? bobo::audio::Direction::Record
                         : media     ? bobo::audio::Direction::Play
                                     : bobo::audio::Direction::Both;
  if (!bobo::audio::open(rx_, tx_, rate_, linkRoute, direction)) {
    end(purpose);
    return false;
  }

  delivered_ = 0;
  txHealthy_ = hasSpeaker;
  flushSpeaker_ = false;
  running_ = true;
  active_ = true;
  tasksRunning_ = static_cast<uint8_t>((hasMic ? 1 : 0) + (hasSpeaker ? 1 : 0));
  if (hasMic) {
    rxHandle_ = rxStack_.start(&VoiceAudio::rxTask, "voice_rx", this, bobo::os::kPriorityAudioIo, bobo::os::Core::App);
  }
  if (hasSpeaker) {
    txHandle_ = txStack_.start(&VoiceAudio::txTask, "voice_tx", this, bobo::os::kPriorityAudioIo, bobo::os::Core::App);
  }
  if ((hasMic && !rxHandle_) || (hasSpeaker && !txHandle_)) {
    LOG_ERR("VOICE", "audio tasks failed to start");
    if (hasMic && !rxHandle_) tasksRunning_--;
    if (hasSpeaker && !txHandle_) tasksRunning_--;
    end(purpose);
    return false;
  }
  LOG_INF("VOICE", "audio up (%u Hz, %s%s)", unsigned(rate_), route_ ? "headset" : "device",
          hasSpeaker ? "" : ", mic-only");
  return true;
}

void VoiceAudio::end(const Purpose purpose) {
  if (lease_.load() != (purpose == Purpose::SystemPlayback ? 2 : 1)) return;
  if (running_.exchange(false)) {
    // Both loops time out within ~100 ms; wait for them to leave.
    while (tasksRunning_.load()) bobo::time::delay(10);  // never recycle a stream underneath its tasks
  }
  rxHandle_ = txHandle_ = nullptr;
  // BoBoLite: the task stacks are internal RAM; an idle mic holds none of it.
  rxStack_.release();
  txStack_.release();
  if (route_ == 0 && bobo::audio::kHasSpeaker) amplifier(false);
  bobo::audio::close(rx_, tx_);
  // A chat that left a headset for the device speaker gets it back.
  if (active_ || prepared_) bt::endSession();
  prepared_ = false;
  route_ = 0;
  aec_.end();
  if (mic_) deletePsramStream(mic_);
  if (speaker_) deletePsramStream(speaker_);
  if (ref_) deletePsramStream(ref_);
  mic_ = speaker_ = ref_ = nullptr;
  capture_ = false;
  playing_ = false;
  active_ = false;
  lease_.store(0);
}

void VoiceAudio::setCapture(bool on) {
  if (lease_.load() == 1) capture_ = on;
}

size_t VoiceAudio::readMic(int16_t* dst, size_t maxSamples, uint32_t timeoutMs) {
  if (lease_.load() != 1 || !mic_) return 0;
  return bobo::audio::pipe_receive(mic_, dst, maxSamples * sizeof(int16_t), bobo::os::ms(timeoutMs)) / sizeof(int16_t);
}

void VoiceAudio::flushMic() {
  if (lease_.load() != 1 || !mic_) return;
  int16_t scratch[kFrame];
  while (bobo::audio::pipe_receive(mic_, scratch, sizeof(scratch), 0) > 0) {
  }
}

size_t VoiceAudio::writeSpeaker(const int16_t* src, size_t samples, uint32_t timeoutMs, const Purpose purpose) {
  if (lease_.load() != (purpose == Purpose::SystemPlayback ? 2 : 1)) return 0;
  if (!bobo::audio::kHasSpeaker) return active_ ? samples : 0;
  if (!speaker_) return 0;
  return bobo::audio::pipe_send(speaker_, src, samples * sizeof(int16_t), bobo::os::ms(timeoutMs)) / sizeof(int16_t);
}

void VoiceAudio::flushSpeaker() {
  if (lease_.load() == 1) flushSpeaker_ = true;
}

bool VoiceAudio::speakerIdle() const {
  return !speaker_ || (!playing_.load() && bobo::audio::pipe_empty(speaker_));
}

void VoiceAudio::rxTask(void* self) {
  static_cast<VoiceAudio*>(self)->rxLoop();
  PsramTask::finish();
}

void VoiceAudio::txTask(void* self) {
  static_cast<VoiceAudio*>(self)->txLoop();
  PsramTask::finish();
}

// Frame buffers live in PSRAM: a 20 ms stereo frame is 2.5 KB, too much for
// the 4 KB task stacks (the tx task also runs the I2C expander calls).
struct FrameBuffers {
  FrameBuffers()
      : slots(static_cast<bobo::audio::Slot*>(
            bobo::mem::alloc(kFrame * kSlots * sizeof(bobo::audio::Slot), bobo::mem::Psram))),
        mono(static_cast<int16_t*>(bobo::mem::alloc(kFrame * sizeof(int16_t), bobo::mem::Psram))) {}
  ~FrameBuffers() {
    bobo::mem::free(slots);
    bobo::mem::free(mono);
  }
  bool ok() const { return slots && mono; }
  bobo::audio::Slot* slots;
  int16_t* mono;
};

// The echo canceller's input, reference and output frames (PSRAM).
struct EchoBuffers {
  explicit EchoBuffers(size_t chunk) : mic(alloc(kFrame)), ref(alloc(kFrame)), out(alloc(kFrame + chunk)) {}
  ~EchoBuffers() {
    bobo::mem::free(mic);
    bobo::mem::free(ref);
    bobo::mem::free(out);
  }
  bool ok() const { return mic && ref && out; }
  static int16_t* alloc(size_t n) {
    return static_cast<int16_t*>(bobo::mem::alloc(n * sizeof(int16_t), bobo::mem::Psram));
  }
  int16_t* mic;
  int16_t* ref;
  int16_t* out;
};

void VoiceAudio::rxLoop() {
  const bobo::audio::In rx = rx_;
  FrameBuffers buf;
  const bool aec = aec_.active();
  EchoBuffers echo(aec ? aec_.chunk() : 0);
  if (aec && !echo.ok()) {
    LOG_ERR("VOICE", "AEC buffers: out of memory");
    tasksRunning_--;
    return;
  }
  bobo::audio::Slot* slots = buf.slots;
  int16_t* mono = buf.mono;
  while (running_ && buf.ok()) {
    size_t got = 0;
    // Milliseconds; a missing module clock times out.
    if (!bobo::audio::read(rx, slots, kFrame * kSlots * sizeof(bobo::audio::Slot), &got, 100) || got == 0) continue;
    const size_t frames = got / (kSlots * sizeof(bobo::audio::Slot));
    uint16_t peak = 0;
    for (size_t i = 0; i < frames; ++i) {
      mono[i] = bobo::audio::micSample(slots[i * kSlots]);
      peak = std::max<uint16_t>(peak, static_cast<uint16_t>(std::abs(int32_t(mono[i]))));
    }
    micPeak_ = peak;
    if (!aec) {
      if (capture_) bobo::audio::pipe_send(mic_, mono, frames * sizeof(int16_t), 0);  // drop when full
      continue;
    }
    // Every mic sample is paired with the next played sample: both run off
    // the module's clock, so the pairing keeps a fixed offset all session.
    for (size_t i = 0; i < frames; ++i) echo.mic[i] = bobo::audio::micSample(slots[i * kSlots], kAecHeadroomBits);
    const size_t refs = bobo::audio::pipe_receive(ref_, echo.ref, frames * sizeof(int16_t), 0) / sizeof(int16_t);
    if (refs < frames) memset(echo.ref + refs, 0, (frames - refs) * sizeof(int16_t));
    const size_t n = aec_.process(echo.mic, echo.ref, frames, echo.out);
    for (size_t i = 0; i < n; ++i) echo.out[i] = saturate(int32_t(echo.out[i]) << kAecHeadroomBits);
    if (capture_ && n) bobo::audio::pipe_send(mic_, echo.out, n * sizeof(int16_t), 0);
  }
  tasksRunning_--;
}

void VoiceAudio::txLoop() {
  const bobo::audio::Out tx = tx_;
  FrameBuffers buf;
  bobo::audio::Slot* slots = buf.slots;
  int16_t* mono = buf.mono;
  constexpr size_t kMonoBytes = kFrame * sizeof(int16_t);
  // With echo cancellation every frame is written, silence included, and
  // also queued as the canceller's reference (see rxLoop).
  const bool aec = aec_.active();
  int16_t ref[kFrame];
  if (!buf.ok()) txHealthy_ = false;
  bool amp = false;
  // A headset session leaves the device speaker off.
  const bool local = route_ == 0;
  uint32_t lastAudioAt = 0;
  while (running_ && buf.ok()) {
    if (flushSpeaker_.exchange(false)) {
      while (bobo::audio::pipe_receive(speaker_, mono, kMonoBytes, 0) > 0) {
      }
    }
    const size_t bytes = bobo::audio::pipe_receive(speaker_, mono, kMonoBytes, aec ? 0 : bobo::os::ms(20));
    if (bytes == 0) {
      playing_ = false;
      speakerLevel_ = 0;
      if (amp && bobo::time::millis() - lastAudioAt > kAmpHoldMs) amp = !amplifier(false);
      if (!aec) continue;
    } else {
      playing_ = true;
      if (!amp && local) {
        amp = amplifier(true);
        if (!amp && lease_.load() == 2) txHealthy_ = false;
      }
    }
    const size_t got = bytes / sizeof(int16_t);
    const size_t frames = aec ? kFrame : got;
    if (got < frames) memset(mono + got, 0, (frames - got) * sizeof(int16_t));
    const uint8_t volume = volume_;
    uint32_t sum = 0;
    for (size_t i = 0; i < frames; ++i) {
      bobo::audio::setFrame(slots + i * kSlots, bobo::audio::speakerSample(mono[i], volume));
      sum += static_cast<uint32_t>(std::abs(int32_t(mono[i])));
    }
    if (got) speakerLevel_ = static_cast<uint16_t>(sum / got * volume / 100);
    if (aec) {
      for (size_t i = 0; i < frames; ++i) ref[i] = bobo::audio::playedSample(slots[i * kSlots]);
      bobo::audio::pipe_send(ref_, ref, frames * sizeof(int16_t), 0);
    }
    const auto* p = reinterpret_cast<const uint8_t*>(slots);
    size_t left = frames * kSlots * sizeof(bobo::audio::Slot);
    while (left && running_) {
      size_t written = 0;
      const bool ok = bobo::audio::write(tx, p, left, &written, 200);
      p += written;
      left -= written;
      if (!ok || !written) break;
    }
    if (got) {
      lastAudioAt = bobo::time::millis();
      const auto sent = frames - (left + kSlots * sizeof(bobo::audio::Slot) - 1) / (kSlots * sizeof(bobo::audio::Slot));
      delivered_.fetch_add(std::min(sent, got));
      if (sent < got) txHealthy_ = false;
    }
  }
  if (amp) amplifier(false);
  tasksRunning_--;
}

VoiceAudio& voiceAudio() {
  static VoiceAudio instance;
  return instance;
}

namespace {
bool headsetOutput() {
  const VoiceAudio& audio = voiceAudio();
  return audio.active() ? audio.headsetRoute() : bt::headsetConnected();
}
}  // namespace

uint8_t outputVolume() {
  return std::min<uint8_t>(headsetOutput() ? SETTINGS.headsetVolume : SETTINGS.speakerVolume, 100);
}

void setSpeakerVolume(const int percent) {
  const auto volume = static_cast<uint8_t>(std::clamp(percent, 0, 100));
  voiceAudio().setVolume(volume);
  (headsetOutput() ? SETTINGS.headsetVolume : SETTINGS.speakerVolume) = volume;
}

}  // namespace voice
