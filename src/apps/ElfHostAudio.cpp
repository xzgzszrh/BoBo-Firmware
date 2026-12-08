// Audio output for ELF apps (bobo_audio_*, app-sdk/include/bobo_app.h).
//
// The app decodes on its own task and writes PCM here. It waits in a PSRAM
// ring (mono, at the app's sample rate, ~5 s) that a small host task drains
// into voice::voiceAudio() in 20 ms chunks, resampled to the speaker's rate.
// VoiceAudio's own queue is 32 s deep, so the drain paces itself by the clock
// and keeps only ~0.25 s queued there: a pause stops within that, and a pause
// or an interruption puts the unplayed part back into the ring (the ring keeps
// the last 0.6 s it played for that). The app task may block for seconds
// (panel refreshes, library scans, JPEG decodes) without the speaker running
// dry, as long as it tops the ring up in between.
#include <Arduino.h>
#include <bobo/time.h>
#include <Logging.h>
#include <bobo/mem.h>
#include <esp_timer.h>
#include <bobo/os.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "ElfHost.h"
#include "ai/CapsuleRecorder.h"
#include "ai/PsramTask.h"
#include "ai/VoiceAssistant.h"
#include "ai/VoiceAudio.h"
#if __has_include("audio/BluetoothAudio.h")
#include "audio/BluetoothAudio.h"
#define ELF_AUDIO_HAS_BT 1
#endif

namespace apps::elfhost {
namespace {

// Ring sizes (mono samples, a power of two): 2^18 is 5.9 s at 44.1 kHz and
// 5.5 s at 48 kHz; high-resolution files get 2^19 / 2^20 (5.5 s at 96 / 192 kHz).
uint32_t ringSizeFor(const uint32_t rate) { return rate <= 48000 ? 1u << 18 : rate <= 96000 ? 1u << 19 : 1u << 20; }
constexpr uint32_t kKeepMs = 600;     // played audio the ring keeps for a rewind
constexpr int64_t kLeadUs = 250000;   // queued in VoiceAudio ahead of the speaker
constexpr uint32_t kChunkMs = 20;     // one writeSpeaker()
constexpr uint32_t kMaxChunk = 48000 * kChunkMs / 1000;
constexpr int kTaps = 48;
constexpr int kLatency = kTaps / 2 + 1;  // input samples the interpolator holds back
constexpr int kPhaseBits = 7;
constexpr int kPhases = 1 << kPhaseBits;
constexpr uint64_t kOne = 1ull << 32;
constexpr uint32_t kStatsEveryMs = 10000;
// VoiceAudio::begin() takes a 1 MB speaker queue in one block (32 s at 16 kHz).
constexpr size_t kVoiceQueueBytes = 32 * 16000 * 2 + 64 * 1024;

struct Engine {
  bobo::os::MutexHandle lock = nullptr;
  std::atomic<bool> running{false};
  std::atomic<bool> taskDone{true};
  bool open = false;
  bool owned = false;  // our begin() holds the speaker session
  bool paused = false;
  bool interrupted = false;
  bool availableSent = false;
  AudioEventSink sink = nullptr;

  uint32_t inRate = 0;
  int channels = 1;
  uint32_t outRate = 0;
  int volume = -1;  // -1: leave the system volume

  int16_t* ring = nullptr;
  uint32_t ringSize = 0, ringMask = 0;
  std::atomic<uint32_t> head{0};  // samples written (app task)
  std::atomic<uint32_t> tail{0};  // samples read (audio task)
  uint32_t keep = 0;

  int16_t* coef = nullptr;  // kPhases x kTaps, Q15
  int16_t hist[kTaps * 2] = {};
  int histPos = 0;
  uint64_t step = kOne;
  uint64_t frac = 0;
  bool bypass = true;

  int16_t* chunk = nullptr;
  int64_t playEndUs = 0;  // when everything handed to VoiceAudio has played (estimate)
  int64_t lastWriteUs = 0;
  uint32_t consumed = 0;  // input samples taken from the ring since open / flush
  bool fed = false;       // audio went out since open / flush / resume
  bool starving = false;
  int64_t starveSinceUs = 0;
  uint32_t underruns = 0;
  uint32_t statsAt = 0;
};

Engine g;
voice::PsramTask feeder{6 * 1024};  // no flash access on it: VoiceAudio calls and logging only

class Guard {
 public:
  Guard() { bobo::os::mutex_lock(g.lock); }
  ~Guard() { bobo::os::mutex_unlock(g.lock); }
  Guard(const Guard&) = delete;
  Guard& operator=(const Guard&) = delete;
};

int16_t saturate(const int32_t v) {
  return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : static_cast<int16_t>(v);
}

void* psram(const size_t bytes) { return bobo::mem::alloc(bytes, bobo::mem::Psram | bobo::mem::Byte); }

void freeBuffers() {
  bobo::mem::free(g.ring);
  bobo::mem::free(g.coef);
  bobo::mem::free(g.chunk);
  g.ring = g.chunk = g.coef = nullptr;
}

// Windowed-sinc (Blackman) interpolator: kPhases sub-sample phases of kTaps
// taps, cut off at 0.9 of the lower Nyquist rate, each phase normalized to
// unity gain. Float math: the S3 has a single-precision FPU.
void buildFilter() {
  g.bypass = g.inRate == g.outRate;
  g.step = (static_cast<uint64_t>(g.inRate) << 32) / g.outRate;
  if (g.bypass) return;
  const float fc = 0.45f * static_cast<float>(std::min(g.inRate, g.outRate)) / static_cast<float>(g.inRate);
  float taps[kTaps];
  for (int p = 0; p < kPhases; ++p) {
    float sum = 0;
    for (int k = 0; k < kTaps; ++k) {
      const float t = static_cast<float>(k - (kTaps / 2 - 1)) - static_cast<float>(p) / kPhases;
      const float x = static_cast<float>(M_PI) * 2.0f * fc * t;
      const float sinc = std::fabs(x) < 1e-6f ? 1.0f : std::sin(x) / x;
      const float n = (t + kTaps / 2.0f) / kTaps;  // 0..1 across the window
      const float win = 0.42f - 0.5f * std::cos(2.0f * static_cast<float>(M_PI) * n) +
                        0.08f * std::cos(4.0f * static_cast<float>(M_PI) * n);
      taps[k] = sinc * win;
      sum += taps[k];
    }
    for (int k = 0; k < kTaps; ++k)
      g.coef[p * kTaps + k] = static_cast<int16_t>(std::lround(taps[k] / sum * 32767.0f));
  }
}

// The next output lands on the first sample pushed after kLatency of them.
void resetResampler() {
  memset(g.hist, 0, sizeof(g.hist));
  g.histPos = 0;
  g.frac = kOne * kLatency;
}

void push(const int16_t s) {
  g.hist[g.histPos] = g.hist[g.histPos + kTaps] = s;
  g.histPos = (g.histPos + 1) % kTaps;
}

// Up to `max` output samples from the ring; fewer when it runs dry.
size_t produce(int16_t* out, const size_t max) {
  uint32_t tail = g.tail.load(std::memory_order_relaxed);
  const uint32_t head = g.head.load(std::memory_order_acquire);
  size_t n = 0;
  if (g.bypass) {
    n = std::min<size_t>(max, head - tail);
    for (size_t i = 0; i < n; ++i) out[i] = g.ring[(tail + i) & g.ringMask];
    tail += n;
    g.consumed += n;
  } else {
    bool dry = false;
    while (n < max) {
      while (g.frac >= kOne) {
        if (tail == head) {
          dry = true;
          break;
        }
        push(g.ring[tail++ & g.ringMask]);
        ++g.consumed;
        g.frac -= kOne;
      }
      if (dry) break;
      const int16_t* h = &g.hist[g.histPos];
      const int16_t* c = &g.coef[(g.frac >> (32 - kPhaseBits)) * kTaps];
      int32_t acc = 0;
      for (int k = 0; k < kTaps; ++k) acc += static_cast<int32_t>(h[k]) * c[k];
      out[n++] = saturate((acc + (1 << 14)) >> 15);
      g.frac += g.step;
    }
  }
  g.tail.store(tail, std::memory_order_release);
  return n;
}

int64_t leadUs(const int64_t now) { return g.playEndUs > now ? g.playEndUs - now : 0; }

uint32_t latency() { return g.bypass ? 0 : kLatency; }

// What VoiceAudio still had queued goes back into the ring (bounded by what
// the ring kept), so the next sample out is the first one not heard.
void rewind(const int64_t now) {
  const uint64_t lead = static_cast<uint64_t>(leadUs(now)) * g.inRate / 1000000 + latency();
  const uint32_t back = std::min<uint32_t>({static_cast<uint32_t>(lead), g.keep, g.consumed});
  g.tail.store(g.tail.load() - back, std::memory_order_release);
  g.consumed -= back;
  resetResampler();
  g.playEndUs = now;
  g.starving = false;
}

void dropQueued() {
  g.tail.store(g.head.load(), std::memory_order_release);
  g.consumed = 0;
  resetResampler();
  if (g.owned) voice::voiceAudio().flushSpeaker();
  g.playEndUs = esp_timer_get_time();
  g.fed = false;
  g.starving = false;
}

bool foreignUser() { return voice::assistant().running() || voice::capsule::busy(); }

uint8_t systemVolume() { return std::min<uint8_t>(SETTINGS.speakerVolume, 100); }

void post(const int code) {
  if (g.sink) g.sink(code);
}

void logStats(const int64_t now) {
  const uint32_t ringMs = (g.head.load() - g.tail.load()) * 1000ull / g.inRate;
  LOG_INF("ELFAUD", "in %u Hz -> %u Hz, ring %u ms, lead %u ms, underruns %u, level %u", unsigned(g.inRate),
          unsigned(g.outRate), unsigned(ringMs), unsigned(leadUs(now) / 1000), unsigned(g.underruns),
          unsigned(voice::voiceAudio().speakerLevel()));
}

// One pass of the audio task, under the lock.
void step() {
  if (!g.open) return;
  auto& audio = voice::voiceAudio();
  const int64_t now = esp_timer_get_time();
  const bool foreign = foreignUser();
  if (g.owned && (foreign || !audio.active())) {
    // The voice chat or a capsule recording took the speaker over (they reuse
    // the open session and end it when done), or someone ended the session.
    if (audio.active()) {
      audio.flushSpeaker();
      audio.setVolume(systemVolume());
    }
    rewind(now);
    g.owned = false;
    g.interrupted = true;
    g.availableSent = false;
    LOG_INF("ELFAUD", "interrupted (%s)", foreign ? "voice chat or recording" : "speaker session ended");
    post(BOBO_AUDIO_EV_INTERRUPTED);
  }
  if (g.interrupted) {
    if (!foreign && !g.availableSent) {
      g.availableSent = true;
      post(BOBO_AUDIO_EV_AVAILABLE);
    }
    return;
  }
  if (!g.owned || g.paused) return;

  // A headset can bring another I2S rate (bt::sampleRate): follow it.
  const uint32_t rate = audio.sampleRate();
  if (rate && rate != g.outRate) {
    LOG_INF("ELFAUD", "speaker rate %u -> %u Hz", unsigned(g.outRate), unsigned(rate));
    g.outRate = rate;
    buildFilter();
  }
  if (g.playEndUs < now) {
    if (g.fed && !g.starving) {
      g.starving = true;
      g.starveSinceUs = g.playEndUs;
      ++g.underruns;
    }
    g.playEndUs = now;
  }
  // The speaker drained sooner than the estimate (its clock runs a bit fast).
  if (audio.speakerIdle() && g.playEndUs - now > 40000 && now - g.lastWriteUs > 80000) g.playEndUs = now;

  const size_t chunk = std::min<size_t>(kMaxChunk, std::max<uint32_t>(1, g.outRate * kChunkMs / 1000));
  while (g.playEndUs - now < kLeadUs) {
    const size_t n = produce(g.chunk, chunk);
    if (!n) break;
    audio.writeSpeaker(g.chunk, n, 0);
    g.playEndUs += static_cast<int64_t>(n) * 1000000 / g.outRate;
    g.lastWriteUs = now;
    if (g.starving) {
      LOG_INF("ELFAUD", "underrun: %u ms without audio", unsigned((now - g.starveSinceUs) / 1000));
      g.starving = false;
    }
    g.fed = true;
  }
  const uint32_t ms = bobo::time::millis();
  if (g.fed && ms - g.statsAt >= kStatsEveryMs) {
    g.statsAt = ms;
    logStats(now);
  }
}

void feederMain(void*) {
  while (g.running.load()) {
    bobo::os::mutex_lock(g.lock);
    step();
    bobo::os::mutex_unlock(g.lock);
    bobo::os::sleep_ms(10);
  }
  g.taskDone = true;
  voice::PsramTask::finish();
}

}  // namespace

size_t audioPsramNeed() { return kVoiceQueueBytes + (1u << 18) * sizeof(int16_t) + 32 * 1024; }

int audioOpen(const uint32_t sampleRate, const int channels, const AudioEventSink sink) {
  if (sampleRate < 8000 || sampleRate > 192000 || channels < 1 || channels > 8) return BOBO_AUDIO_ERR_INVALID;
  if (!voice::VoiceAudio::hasSpeaker()) return BOBO_AUDIO_ERR_UNSUPPORTED;
  if (!g.lock) g.lock = bobo::os::mutex_create();
  if (!g.lock) return BOBO_AUDIO_ERR_NOMEM;
  if (g.open) {
    Guard guard;
    g.sink = sink;
    g.channels = channels;
    if (sampleRate != g.inRate) {
      const uint32_t want = ringSizeFor(sampleRate);
      if (want > g.ringSize) {
        if (auto* bigger = static_cast<int16_t*>(psram(want * sizeof(int16_t)))) {
          bobo::mem::free(g.ring);
          g.ring = bigger;
          g.ringSize = want;
          g.ringMask = want - 1;
        }
      }
      g.inRate = sampleRate;
      g.keep = sampleRate * kKeepMs / 1000;
      g.head = 0;
      g.tail = 0;
      dropQueued();
      if (g.outRate) buildFilter();
    }
    return BOBO_AUDIO_OK;
  }
  if (foreignUser()) return BOBO_AUDIO_ERR_BUSY;
  auto& audio = voice::voiceAudio();
  // VoiceAudio takes its 1 MB queue in begin(): it goes first, while PSRAM
  // still has its largest block.
  const uint32_t t0 = bobo::time::millis();
  if (!audio.begin()) return BOBO_AUDIO_ERR_DEVICE;
  g.ringSize = ringSizeFor(sampleRate);
  g.ringMask = g.ringSize - 1;
  g.ring = static_cast<int16_t*>(psram(g.ringSize * sizeof(int16_t)));
  g.coef = static_cast<int16_t*>(psram(kPhases * kTaps * sizeof(int16_t)));
  g.chunk = static_cast<int16_t*>(psram(kMaxChunk * sizeof(int16_t)));
  if (!g.ring || !g.coef || !g.chunk) {
    freeBuffers();
    audio.end();
    return BOBO_AUDIO_ERR_NOMEM;
  }
  g.inRate = sampleRate;
  g.channels = channels;
  g.keep = sampleRate * kKeepMs / 1000;
  g.head = 0;
  g.tail = 0;
  g.consumed = 0;
  g.outRate = audio.sampleRate();
  buildFilter();
  resetResampler();
  if (g.volume >= 0) audio.setVolume(static_cast<uint8_t>(g.volume));
  g.owned = true;
  g.paused = false;
  g.interrupted = false;
  g.availableSent = false;
  g.fed = false;
  g.starving = false;
  g.underruns = 0;
  g.sink = sink;
  g.playEndUs = esp_timer_get_time();
  g.open = true;
  g.running = true;
  g.taskDone = false;
  // Above the app task (1) and the UI, below VoiceAudio's own tasks (10).
  if (!feeder.start(&feederMain, "elf_audio", nullptr, 5, bobo::os::Core::App)) {
    g.running = false;
    g.taskDone = true;
    audioClose();
    return BOBO_AUDIO_ERR_NOMEM;
  }
  LOG_INF("ELFAUD", "open %u Hz x%d -> %u Hz (start %u ms), PSRAM free %u largest %u", unsigned(sampleRate),
          channels, unsigned(g.outRate), unsigned(bobo::time::millis() - t0),
          unsigned(bobo::mem::free_size(bobo::mem::Psram)),
          unsigned(bobo::mem::largest_free_block(bobo::mem::Psram)));
  return BOBO_AUDIO_OK;
}

size_t audioWrite(const int16_t* pcm, const size_t frames) {
  if (!pcm || !frames || !g.open) return 0;
  Guard guard;
  if (!g.open) return 0;
  const uint32_t head = g.head.load(std::memory_order_relaxed);
  const uint32_t used = head - g.tail.load(std::memory_order_acquire);
  const uint32_t room = used + g.keep < g.ringSize ? g.ringSize - g.keep - used : 0;
  const size_t n = std::min<size_t>(frames, room);
  const int ch = g.channels;
  for (size_t i = 0; i < n; ++i) {
    const int16_t* f = pcm + i * ch;
    int32_t s = f[0];
    if (ch == 2) {
      s = (s + f[1]) >> 1;
    } else if (ch > 2) {
      for (int c = 1; c < ch; ++c) s += f[c];
      s /= ch;
    }
    g.ring[(head + i) & g.ringMask] = static_cast<int16_t>(s);
  }
  g.head.store(head + n, std::memory_order_release);
  return n;
}

size_t audioSpace() {
  if (!g.open) return 0;
  const uint32_t used = g.head.load() - g.tail.load();
  return used + g.keep < g.ringSize ? g.ringSize - g.keep - used : 0;
}

uint32_t audioPlayed() {
  if (!g.open) return 0;
  Guard guard;
  const uint64_t lead = static_cast<uint64_t>(leadUs(esp_timer_get_time())) * g.inRate / 1000000;
  const uint64_t back = lead + latency();
  return g.consumed > back ? static_cast<uint32_t>(g.consumed - back) : 0;
}

uint32_t audioBufferedMs() {
  if (!g.open) return 0;
  Guard guard;
  const uint64_t ring = g.head.load() - g.tail.load();
  return static_cast<uint32_t>(ring * 1000 / g.inRate + leadUs(esp_timer_get_time()) / 1000);
}

int audioPause(const bool paused) {
  if (!g.open) return BOBO_AUDIO_ERR_INVALID;
  auto& audio = voice::voiceAudio();
  {
    Guard guard;
    const int64_t now = esp_timer_get_time();
    if (paused) {
      if (!g.paused) {
        g.paused = true;
        if (g.owned) {
          audio.flushSpeaker();
          rewind(now);
        }
      }
      return BOBO_AUDIO_OK;
    }
    if (!g.interrupted) {
      g.paused = false;
      g.playEndUs = now;
      return BOBO_AUDIO_OK;
    }
    if (foreignUser()) return BOBO_AUDIO_ERR_BUSY;
  }
  // Interrupted: start a new speaker session. begin() blocks while the module
  // wakes; the audio task idles meanwhile (still interrupted).
  if (!audio.begin()) return BOBO_AUDIO_ERR_DEVICE;
  Guard guard;
  if (g.volume >= 0) audio.setVolume(static_cast<uint8_t>(g.volume));
  g.outRate = audio.sampleRate();
  buildFilter();
  resetResampler();
  g.owned = true;
  g.interrupted = false;
  g.paused = false;
  g.fed = false;
  g.playEndUs = esp_timer_get_time();
  LOG_INF("ELFAUD", "resumed after an interruption");
  return BOBO_AUDIO_OK;
}

void audioFlush() {
  if (!g.open) return;
  Guard guard;
  dropQueued();
}

void audioSetVolume(const int percent) {
  g.volume = std::clamp(percent, 0, 100);
  if (!g.open) return;
  Guard guard;
  if (g.owned) voice::voiceAudio().setVolume(static_cast<uint8_t>(g.volume));
}

int audioState() {
  if (!g.open) return BOBO_AUDIO_CLOSED;
  if (g.interrupted) return BOBO_AUDIO_INTERRUPTED;
  return g.paused ? BOBO_AUDIO_PAUSED : BOBO_AUDIO_PLAYING;
}

int audioRoute(char* name, const size_t size) {
  if (name && size) name[0] = '\0';
#if ELF_AUDIO_HAS_BT
  if (bt::headsetConnected()) {
    if (name && size) snprintf(name, size, "%s", bt::headsetName());
    return BOBO_AUDIO_ROUTE_HEADSET;
  }
#endif
  return BOBO_AUDIO_ROUTE_SPEAKER;
}

void audioClose() {
  if (!g.lock) return;
  if (g.running.exchange(false)) {
    for (int i = 0; i < 100 && !g.taskDone.load(); ++i) bobo::os::sleep_ms(5);
  }
  Guard guard;
  if (g.open) {
    auto& audio = voice::voiceAudio();
    if (g.owned) {
      audio.flushSpeaker();
      audio.setVolume(systemVolume());
      audio.end();
    }
    LOG_INF("ELFAUD", "closed (%u underruns)", unsigned(g.underruns));
  }
  freeBuffers();
  g.open = false;
  g.owned = false;
  g.paused = false;
  g.interrupted = false;
  g.sink = nullptr;
  g.volume = -1;
  g.head = 0;
  g.tail = 0;
}

}  // namespace apps::elfhost
