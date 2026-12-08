#pragma once
// Linux test ports for the production ESP adapter: real files + worker thread,
// simulated short writes/clocked mono device. No test double for the catalog, service,
// decoder, resampler, checkpoint format, dispatch path or host output state machine.
#include <fcntl.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
using namespace std::chrono_literals;
namespace sim {
inline std::thread worker;
inline std::atomic<bool> shutdown{false}, legacy{false}, broken{false}, headset{false};
inline std::atomic<unsigned> writes{0}, peak{0}, opens{0}, files{0};
inline std::string root;
}  // namespace sim
inline int64_t esp_timer_get_time() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
using portMUX_TYPE = std::mutex;
#define portMUX_INITIALIZER_UNLOCKED \
  {                                  \
  }
#define portENTER_CRITICAL(m) (m)->lock()
#define portEXIT_CRITICAL(m) (m)->unlock()
using TickType_t = unsigned;
using TaskHandle_t = void*;
constexpr unsigned portMAX_DELAY = ~0u, pdTRUE = 1;
#define pdMS_TO_TICKS(t) (t)
inline void vTaskDelay(unsigned ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks)); }
namespace sim {
enum class Fail { None, Lane, Ack, Inbox, Task };
inline Fail fail = Fail::None;
inline std::atomic<unsigned> heapCalls{0}, laneAttempts{0}, taskStarts{0}, liveAcks{0};
}  // namespace sim
// The ESP32 values: converted code passes bobo::mem caps, which have them on the host too (lib/bobo-hal/host).
constexpr int MALLOC_CAP_SPIRAM = 1 << 10, MALLOC_CAP_8BIT = 1 << 2, MALLOC_CAP_INTERNAL = 1 << 11;
inline void* heap_caps_malloc(size_t n, int caps) {
  ++sim::heapCalls;
  if (caps & MALLOC_CAP_INTERNAL) {
    assert(caps == (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    ++sim::laneAttempts;
    if (sim::fail == sim::Fail::Lane) return nullptr;
  }
  return malloc(n);
}
inline void* heap_caps_realloc(void* p, size_t n, int) {
  ++sim::heapCalls;
  return realloc(p, n);
}
inline void heap_caps_free(void* p) { free(p); }
struct StaticSemaphore_t {
  std::mutex m;
  std::condition_variable cv;
  bool token = false;
};
using SemaphoreHandle_t = StaticSemaphore_t*;
inline auto xSemaphoreCreateMutexStatic(SemaphoreHandle_t s) {
  s->token = true;
  return s;
}
inline SemaphoreHandle_t xSemaphoreCreateBinaryStatic(SemaphoreHandle_t s) {
  if (sim::fail == sim::Fail::Ack) return nullptr;
  ++sim::liveAcks;
  return s;
}
inline void vSemaphoreDelete(SemaphoreHandle_t) { --sim::liveAcks; }
inline void xSemaphoreTake(SemaphoreHandle_t s, unsigned) {
  std::unique_lock lock(s->m);
  s->cv.wait(lock, [&] { return s->token; });
  s->token = false;
}
inline void xSemaphoreGive(SemaphoreHandle_t s) {
  std::lock_guard lock(s->m);
  s->token = true;
  s->cv.notify_one();
}
struct StaticQueue_t {
  std::mutex m;
  std::condition_variable cv;
  void* slot = nullptr;
};
using QueueHandle_t = StaticQueue_t*;
namespace sim {
inline QueueHandle_t queue;
struct Exit {};
}  // namespace sim
inline QueueHandle_t xQueueCreateStatic(int, int, uint8_t*, QueueHandle_t q) {
  assert(!sim::queue);
  return sim::queue = sim::fail == sim::Fail::Inbox ? nullptr : q;
}
inline void vQueueDelete(QueueHandle_t q) {
  assert(sim::queue == q);
  sim::queue = nullptr;
}
inline void xQueueSend(QueueHandle_t q, const void* p, unsigned) {
  std::lock_guard lock(q->m);
  assert(!q->slot);
  memcpy(&q->slot, p, sizeof(q->slot));
  q->cv.notify_one();
}
inline bool xQueueReceive(QueueHandle_t q, void* p, unsigned ticks) {
  std::unique_lock lock(q->m);
  q->cv.wait_for(lock, std::chrono::milliseconds(ticks), [&] { return q->slot || sim::shutdown; });
  if (sim::shutdown) throw sim::Exit{};
  if (!q->slot) return false;
  memcpy(p, &q->slot, sizeof(q->slot));
  q->slot = nullptr;
  return true;
}
constexpr int pdPASS = 1;
template<class Handle>
int xTaskCreatePinnedToCoreWithCaps(void (*fn)(void*), const char*, unsigned bytes, void* arg, int prio,
                                    Handle* handle, int core, int caps) {
  assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) && bytes == 40 * 1024 && prio == 4 && core == 1);
  if (sim::fail == sim::Fail::Task) return 0;
  ++sim::taskStarts;
  *handle = static_cast<Handle>(arg);
  sim::worker = std::thread([=] {
    try { fn(arg); } catch (const sim::Exit&) {}
  });
  return pdPASS;
}
namespace voice {
struct PsramTask {
  explicit PsramTask(int) {}
  TaskHandle_t start(void (*fn)(void*), const char*, void* p, int, int) {
    sim::worker = std::thread([=] {
      try {
        fn(p);
      } catch (const sim::Exit&) {
      }
    });
    return this;
  }
};
struct VoiceAudio {
  enum class Purpose { Playback, Chat, SystemPlayback };
  uint64_t queued = 0;
  int64_t started = 0;
  bool leased = false, phones = false;
  static bool supported() { return true; }
  static bool hasSpeaker() { return true; }
  bool legacyReserved() const { return sim::legacy; }
  bool active() const { return leased || sim::legacy; }
  bool begin(Purpose) {
    assert(!active());
    leased = true;
    phones = sim::headset;
    queued = 0;
    started = esp_timer_get_time();
    return true;
  }
  void end(Purpose) {
    assert(leased && !sim::legacy);
    leased = false;
  }
  uint32_t sampleRate() const { return phones ? 44100 : 16000; }
  bool headsetRoute() const { return phones; }
  bool txHealthy() const { return !sim::broken; }
  uint32_t deliveredSamples() const {
    return std::min<uint64_t>(queued, uint64_t(esp_timer_get_time() - started) * sampleRate() / 1000000);
  }
  size_t writeSpeaker(const int16_t* src, size_t n, unsigned, Purpose) {
    assert(leased);
    n = std::min<size_t>(n, 37);  // real adapter must retain partial writes
    for (size_t i = 0; i < n; ++i) sim::peak = std::max(sim::peak.load(), unsigned(std::abs(int(src[i]))));
    sim::writes += n;
    queued += n;
    return n;
  }
};
inline VoiceAudio& voiceAudio() {
  static VoiceAudio v;
  return v;
}
inline std::atomic<int> volume{50};
inline uint8_t outputVolume() { return volume; }
inline void setSpeakerVolume(int v) { volume = std::clamp(v, 0, 100); }
}  // namespace voice
#define BOBO_SD_DATA_DIR "/.bobo"
namespace sdpaths {
inline constexpr const char* kDataDir = BOBO_SD_DATA_DIR;
}
struct HalFile {
  struct Close {
    void operator()(FILE* f) const {
      fclose(f);
      --sim::files;
    }
  };
  std::unique_ptr<FILE, Close> f;
  std::string path;
  bool dir = false;
  explicit operator bool() const { return bool(f) || dir; }
  bool isDirectory() const { return dir; }
  size_t getName(char* p, size_t n) { return snprintf(p, n, "%s", std::filesystem::path(path).filename().c_str()); }
  uint64_t fileSize64() { return std::filesystem::file_size(path); }
  uint32_t modificationTime() { return 42; }
  bool seek64(uint64_t p) { return f && fseeko(f.get(), p, SEEK_SET) == 0; }
  int read(void* p, size_t n) { return fread(p, 1, n, f.get()); }
  size_t write(const void* p, size_t n) { return fwrite(p, 1, n, f.get()); }
  bool close() {
    f.reset();
    return true;
  }
};
inline struct TestStorage {
  HalFile open(const char* p, int mode) {
    ++sim::opens;
    HalFile f;
    f.path = sim::root + p;
    f.dir = std::filesystem::is_directory(f.path);
    if (!f.dir) {
      f.f.reset(fopen(f.path.c_str(), mode ? "wb" : "rb"));
      if (f.f) ++sim::files;
    }
    return f;
  }
  bool ensureDirectoryExists(const char* p) {
    std::filesystem::create_directories(sim::root + p);
    return true;
  }
  bool replaceFile(const char* a, const char* b) { return !rename((sim::root + a).c_str(), (sim::root + b).c_str()); }
  bool remove(const char* a) { return !std::remove((sim::root + a).c_str()); }
} Storage;
// Not used by playback; base64 functions are removed by linker section GC.
extern "C" int mbedtls_base64_encode(unsigned char*, size_t, size_t*, const unsigned char*, size_t);
extern "C" int mbedtls_base64_decode(unsigned char*, size_t, size_t*, const unsigned char*, size_t);
