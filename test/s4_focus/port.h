#pragma once
// Extend the clocked TX/file/queue test port without changing the playback-only suite.
#define voice media_port
#define Storage mediaStorage
#define TaskHandle_t MediaTaskHandle
#include "../s4_playback/sim.h"
#undef TaskHandle_t
#undef Storage
#undef voice

namespace host {
inline const auto mainThread = std::this_thread::get_id();
inline bool onMain() { return std::this_thread::get_id() == mainThread; }
inline thread_local bool assistantLocked = false;
inline bool failMutex = false, failTask = false, failPrepare = false;
inline std::atomic<bool> lowRam{false}, childStop{false};
inline std::atomic<int> ends{0}, micStarts{0}, mediaStarts{0};
inline std::thread capsule, chat, child;
// Put the test at a specific instruction boundary, independent of host scheduling.
struct Gate {
  std::mutex m;
  std::condition_variable cv;
  bool armed = false, arrived = false;
  void arm() { std::lock_guard l(m); arrived = false; armed = true; }
  void visit() {
    std::unique_lock l(m);
    if (!armed) return;
    arrived = true;
    cv.notify_all();
    assert(cv.wait_for(l, 5s, [&]{ return !armed; }));
  }
  void wait() { std::unique_lock l(m); assert(cv.wait_for(l, 5s, [&]{ return arrived; })); }
  void release() { std::lock_guard l(m); armed = false; cv.notify_all(); }
};
inline Gate recEntry, childExit, fileRemove;
}  // namespace host

struct tskTaskControlBlock {};
using TaskHandle_t = tskTaskControlBlock*;
struct QueueDefinition { std::mutex m; };
inline QueueDefinition* xSemaphoreCreateMutex() {
  static QueueDefinition m;
  assert(host::onMain());
  return host::failMutex ? nullptr : &m;
}
inline void xSemaphoreTake(QueueDefinition* s, unsigned) {
  assert(s && !host::assistantLocked);
  s->m.lock();
  host::assistantLocked = true;
}
inline void xSemaphoreGive(QueueDefinition* s) {
  assert(host::assistantLocked);
  host::assistantLocked = false;
  s->m.unlock();
}
inline uint32_t millis() { return esp_timer_get_time() / 1000; }
inline void delay(unsigned ms) { vTaskDelay(ms); }
inline uint32_t esp_random() { return 42; }
inline size_t heap_caps_get_free_size(int) { return host::lowRam ? 1 : 65536; }
inline size_t heap_caps_get_minimum_free_size(int i) { return heap_caps_get_free_size(i); }
inline size_t heap_caps_get_largest_free_block(int i) { return heap_caps_get_free_size(i); }
template<class... T> void ignoreLog(T&&...) {}
#define LOG_INF(...) ignoreLog(__VA_ARGS__)
#define LOG_ERR(...) ignoreLog(__VA_ARGS__)
#define tr(label) #label
namespace sdpaths {
inline constexpr const char *kCapsulesDir = "/.bobo/capsules", *kCapsulesFailedDir = "/.bobo/failed";
}
inline struct FocusStorage : TestStorage {
  std::atomic<bool> failReplace{false};
  bool replaceFile(const char* a, const char* b) { return !failReplace && TestStorage::replaceFile(a, b); }
  bool ready() { return true; }
  bool openFileForWrite(const char*, const char* p, HalFile& file) { file = open(p, O_WRONLY); return bool(file); }
  bool rename(const char* a, const char* b) { return replaceFile(a, b); }
  bool remove(const char* a) { host::fileRemove.visit(); return TestStorage::remove(a); }
} Storage;

namespace voice {
struct PsramTask {
  explicit PsramTask(unsigned bytes) : media(bytes) {}
  TaskHandle_t start(void (*fn)(void*), const char* name, void* p, int priority, int core) {
    assert(host::onMain());
    if (!strcmp(name, "local_media")) {
      media.start(fn, name, p, priority, core);
    } else {
      if (host::failTask) return nullptr;
      const bool record = !strcmp(name, "capsule_rec");
      assert(record || !strcmp(name, "voice_chat"));
      auto& t = record ? host::capsule : host::chat;
      if (t.joinable()) t.join();
      t = std::thread([=]{
        if (record) host::recEntry.visit();
        try { fn(p); } catch (const sim::Exit&) {}
      });
    }
    return &handle;
  }
  [[noreturn]] static void finish() { throw sim::Exit{}; }
  media_port::PsramTask media;
  tskTaskControlBlock handle;
};
struct OpusEnc {
  bool begin(unsigned) { return true; }
  bool setBitrate(int) { return true; }
  int encode(const int16_t*, size_t, uint8_t*, size_t) { assert(false); return 0; }
};
struct VoiceAudio : media_port::VoiceAudio {
  static constexpr unsigned kSampleRate = 16000;
  bool prepare(Purpose p) {
    assert(p == Purpose::Chat && !host::assistantLocked && !leased);
    if (host::failPrepare) return false;
    sim::legacy = true;
    return true;
  }
  bool begin(Purpose p) {
    if (p == Purpose::SystemPlayback) {
      assert(!host::onMain() && !sim::legacy);
      ++host::mediaStarts;
      return media_port::VoiceAudio::begin(p);
    }
    assert(!host::onMain() && !host::child.joinable());
    if (!prepare(p)) return false;
    host::childStop = false;
    host::child = std::thread([] {
      while (!host::childStop) delay(1);
      host::childExit.visit();  // model the last outstanding RX/TX task in VoiceAudio::end
    });
    ++host::micStarts;
    return true;
  }
  void end(Purpose p = Purpose::Playback) {
    assert(!host::assistantLocked);
    if (p == Purpose::SystemPlayback) {
      assert(!host::onMain());
      return media_port::VoiceAudio::end(p);
    }
    ++host::ends;
    if (host::child.joinable()) {
      assert(!host::onMain());
      host::childStop = true;
      host::child.join();
    }
    sim::legacy = false;
  }
  uint16_t micPeak() const { return 0; }
  void flushMic() {}
  void setCapture(bool) {}
  size_t readMic(int16_t*, size_t, unsigned ticks) { if (ticks) delay(1); return 0; }
};
inline VoiceAudio& voiceAudio() { static VoiceAudio audio; return audio; }
using media_port::outputVolume;
using media_port::setSpeakerVolume;
constexpr int kCapTools = 1;
inline bool selectedServiceHas(int) { return false; }
}  // namespace voice

// No remote services in this test. The assistant runs its real session/stop/restart loop.
struct JsonObjectConst {};
inline void serializeJson(JsonObjectConst, std::string&) {}
inline void deviceSecret(uint8_t*) { assert(host::onMain()); }
namespace NetworkStartup {
inline void initWifi() { assert(host::onMain() && !host::assistantLocked); }
struct Exclusive { explicit Exclusive(const std::atomic<bool>*) {} };
struct WifiLease {
  WifiLease(bool, bool) {}
  bool wait(unsigned, const std::atomic<bool>*) { return true; }
  void release() {}
};
struct Transfer { ~Transfer() {} };
}
namespace bobocloud { inline void aiGateway(std::string&, std::string&) {} }
namespace mcp {
using ToolVector = std::string;
struct ToolList { ToolVector tools; };
using ToolListPtr = std::shared_ptr<ToolList>;
struct Service {
  ToolListPtr tools(unsigned) { return {}; }
  bool call(const char*, const char*, std::string&, unsigned, const std::atomic<bool>*) { return false; }
};
inline Service& service() { static Service s; return s; }
inline void trimIdle(bool) {}
}
