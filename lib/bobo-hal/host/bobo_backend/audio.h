// bobo-hal host backend for <bobo/audio.h> (PC unit tests): a loopback "board". The link is one in-memory codec
// (host::link()): what the device plays is appended to host::link().played, what the mic hears is what the test
// queued with host::hearMic(). Slots are plain 16-bit mono PCM (no module scaling); the volume curve is the same
// squared software gain the ESP32 boards use. Pipes are byte rings in the control block the caller allocated, with
// the same capacity rule as a FreeRTOS static stream buffer (storage of n bytes holds n - 1). Thread-safe: the
// audio service's tasks run on real threads in the tests.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

namespace bobo::audio {

namespace host {
struct Link {
  std::mutex m;
  std::condition_variable cv;
  std::vector<int16_t> mic;     // queued for capture (front first)
  std::vector<int16_t> played;  // everything written to the output
  uint32_t rate = 0;
  Route route = Route::Speaker;
  Direction direction = Direction::Both;
  bool open = false;
  int opens = 0;
  bool failOpen = false;  // the next open() fails
  bool amp = false;
  int ampSwitches = 0;
};
inline Link& link() {
  static Link l;
  return l;
}
// What the mic hears next (link slots = PCM here).
inline void hearMic(const int16_t* pcm, size_t n) {
  Link& l = link();
  {
    std::lock_guard<std::mutex> lock(l.m);
    l.mic.insert(l.mic.end(), pcm, pcm + n);
  }
  l.cv.notify_all();
}
inline std::vector<int16_t> played() {
  std::lock_guard<std::mutex> lock(link().m);
  return link().played;
}
}  // namespace host

// ---- the board --------------------------------------------------------------------------------------------------
inline constexpr bool kHasSpeaker = true;
inline constexpr bool kHasMic = true;
inline constexpr bool kSupported = kHasSpeaker && kHasMic;
inline bool amplifier(bool on) {
  std::lock_guard<std::mutex> lock(host::link().m);
  if (host::link().amp != on) ++host::link().ampSwitches;
  host::link().amp = on;
  return true;
}
inline constexpr uint32_t kMediaRate = 0;  // as ESP32 (the tests' timing models assume it)
inline uint32_t outputDelayFrames(uint32_t rate) { return 960 + rate / 10; }
inline constexpr int kWordClockPin = -1;
inline constexpr int kBitClockPin = -1;
inline uint32_t countEdges(int, uint32_t) { return 0; }

// ---- link frames ------------------------------------------------------------------------------------------------
using Slot = int16_t;
inline constexpr size_t kSlotsPerFrame = 1;
inline int16_t micSample(Slot slot, int extraShift = 0) { return static_cast<int16_t>(slot >> extraShift); }
inline Slot speakerSample(int16_t s, uint8_t volume) {
  return static_cast<Slot>(static_cast<int32_t>(s) * volume * volume / 10000);
}
inline int16_t playedSample(Slot slot) { return slot; }
inline void setFrame(Slot* frame, Slot slot) { frame[0] = slot; }

// ---- the link ---------------------------------------------------------------------------------------------------
inline bool open(In& in, Out& out, const uint32_t& rate, Route route, Direction direction) {
  host::Link& l = host::link();
  std::lock_guard<std::mutex> lock(l.m);
  if (l.failOpen) {
    l.failOpen = false;
    return false;
  }
  l.rate = rate;
  l.route = route;
  l.direction = direction;
  l.open = true;
  ++l.opens;
  in.handle = &l;
  out.handle = &l;
  return true;
}

inline void close(In& in, Out& out) {
  if (in.handle || out.handle) {
    std::lock_guard<std::mutex> lock(host::link().m);
    host::link().open = false;
  }
  host::link().cv.notify_all();
  out.handle = in.handle = nullptr;
}

inline bool read(In in, void* dst, size_t bytes, size_t* got, uint32_t timeoutMs) {
  *got = 0;
  if (!in.handle) return false;
  host::Link& l = *in.handle;
  std::unique_lock<std::mutex> lock(l.m);
  if (!(static_cast<uint8_t>(l.direction) & static_cast<uint8_t>(Direction::Record))) {
    l.cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return !l.open; });  // not recording: a timeout
    return true;
  }
  l.cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] { return !l.mic.empty() || !l.open; });
  const size_t n = std::min(bytes / sizeof(Slot), l.mic.size());
  std::memcpy(dst, l.mic.data(), n * sizeof(Slot));
  l.mic.erase(l.mic.begin(), l.mic.begin() + static_cast<std::ptrdiff_t>(n));
  *got = n * sizeof(Slot);
  return true;
}

inline bool write(Out out, const void* src, size_t bytes, size_t* written, uint32_t) {
  *written = 0;
  if (!out.handle) return false;
  host::Link& l = *out.handle;
  std::lock_guard<std::mutex> lock(l.m);
  const auto* s = static_cast<const Slot*>(src);
  l.played.insert(l.played.end(), s, s + bytes / sizeof(Slot));
  *written = bytes / sizeof(Slot) * sizeof(Slot);
  return true;
}

// ---- PCM queues -------------------------------------------------------------------------------------------------
struct PipeControl {
  std::mutex m;
  std::condition_variable cv;
  uint8_t* storage = nullptr;
  size_t capacity = 0;  // usable bytes (storage size - 1)
  size_t trigger = 1;
  size_t head = 0;
  size_t count = 0;
};

inline Pipe pipe_create_static(size_t capacity, size_t trigger, uint8_t* storage, PipeControl* control) {
  if (!storage || !control || capacity < 2) return nullptr;
  auto* p = new (control) PipeControl();
  p->storage = storage;
  p->capacity = capacity - 1;
  p->trigger = trigger ? trigger : 1;
  return p;
}
inline void pipe_static_buffers(Pipe pipe, uint8_t** storage, PipeControl** control) {
  *storage = pipe->storage;
  *control = pipe;
}
inline void pipe_delete(Pipe pipe) { pipe->~PipeControl(); }

// FreeRTOS stream buffer rules: a send waits (up to `wait`) for room for all its bytes, then writes what fits; a
// receive blocks only while the pipe is empty and wakes once `trigger` bytes are queued, then takes what is there.
inline size_t pipe_send(Pipe pipe, const void* src, size_t bytes, os::Ticks wait) {
  std::unique_lock<std::mutex> lock(pipe->m);
  if (wait) {
    pipe->cv.wait_for(lock, std::chrono::milliseconds(wait), [&] { return pipe->capacity - pipe->count >= bytes; });
  }
  const size_t n = std::min(bytes, pipe->capacity - pipe->count);
  const auto* s = static_cast<const uint8_t*>(src);
  for (size_t i = 0; i < n; ++i) pipe->storage[(pipe->head + pipe->count + i) % pipe->capacity] = s[i];
  pipe->count += n;
  pipe->cv.notify_all();
  return n;
}

inline size_t pipe_receive(Pipe pipe, void* dst, size_t bytes, os::Ticks wait) {
  std::unique_lock<std::mutex> lock(pipe->m);
  if (wait && pipe->count == 0) {
    pipe->cv.wait_for(lock, std::chrono::milliseconds(wait), [&] { return pipe->count >= pipe->trigger; });
  }
  const size_t n = std::min(bytes, pipe->count);
  auto* d = static_cast<uint8_t*>(dst);
  for (size_t i = 0; i < n; ++i) d[i] = pipe->storage[(pipe->head + i) % pipe->capacity];
  pipe->head = (pipe->head + n) % pipe->capacity;
  pipe->count -= n;
  pipe->cv.notify_all();
  return n;
}

inline bool pipe_empty(Pipe pipe) {
  std::lock_guard<std::mutex> lock(pipe->m);
  return pipe->count == 0;
}

}  // namespace bobo::audio
