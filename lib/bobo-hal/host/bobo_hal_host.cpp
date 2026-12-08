// bobo-hal host backend: default definitions for PC unit tests, on the C++ standard library.
//
// Every definition is a weak symbol: a test that needs other behaviour (a fake clock, a failing allocation,
// counted task notifications) defines that function itself and its definition wins at link time; the rest
// keep these defaults. Never part of a firmware build (lib/bobo-hal/library.json builds only esp32/).
//
//   g++ -std=c++17 ... -I lib/bobo-hal/include -I lib/bobo-hal/host lib/bobo-hal/host/bobo_hal_host.cpp -pthread
#include <bobo/appabi.h>
#include <bobo/display.h>
#include <bobo/kv.h>
#include <bobo/mem.h>
#include <bobo/os.h>
#include <bobo/power.h>
#include <bobo/ota.h>
#include <bobo/sys.h>
#include <bobo/time.h>

#include <pthread.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define BOBO_HOST_WEAK __attribute__((weak))

namespace {

using Clock = std::chrono::steady_clock;
const Clock::time_point kStart = Clock::now();

struct HostTask {
  HostTask(const char* n, uint32_t s) : name(n), stackBytes(s) {}
  const char* name;
  uint32_t stackBytes;
  std::mutex m;
  std::condition_variable cv;
  uint32_t notified = 0;
};

HostTask* self() {
  thread_local HostTask* t = nullptr;
  if (!t) t = new HostTask("main", 8192);  // a thread not made by spawn(): the test's main thread
  return t;
}
thread_local HostTask* tlsTask = nullptr;
HostTask* current() { return tlsTask ? tlsTask : self(); }

// Waits on cv until pred() or the ticks (ms) run out; kForever waits without limit.
template <class Pred>
bool waitFor(std::unique_lock<std::mutex>& lk, std::condition_variable& cv, bobo::os::Ticks wait, Pred pred) {
  if (wait == bobo::os::kForever) {
    cv.wait(lk, pred);
    return true;
  }
  return cv.wait_for(lk, std::chrono::milliseconds(wait), pred);
}

struct HostLock {
  explicit HostLock(bool r) : recursive(r) {}
  bool recursive;
  std::mutex m;
  std::condition_variable cv;
  HostTask* owner = nullptr;
  uint32_t depth = 0;
};

bool lock(HostLock* l, bobo::os::Ticks wait) {
  HostTask* me = current();
  std::unique_lock<std::mutex> lk(l->m);
  if (l->recursive && l->owner == me) {
    ++l->depth;
    return true;
  }
  if (!waitFor(lk, l->cv, wait, [&] { return l->owner == nullptr; })) return false;
  l->owner = me;
  l->depth = 1;
  return true;
}

bool unlock(HostLock* l) {
  std::lock_guard<std::mutex> lk(l->m);
  if (l->owner != current()) return false;
  if (--l->depth == 0) {
    l->owner = nullptr;
    l->cv.notify_one();
  }
  return true;
}

struct HostSem {
  HostSem(uint32_t mx, uint32_t c) : max(mx), count(c) {}
  uint32_t max, count;
  std::mutex m;
  std::condition_variable cv;
};

struct HostQueue {
  HostQueue(uint32_t d, uint32_t b) : depth(d), itemBytes(b) {}
  uint32_t depth, itemBytes;
  std::deque<std::vector<unsigned char>> items;
  std::mutex m;
  std::condition_variable cv;
};

int64_t utcOffset = 0;  // setUtcSeconds() moves this process's clock, never the PC's

// A panel without glass: an 800x480 1-bit frame in memory, every submit() counted.
constexpr uint16_t kPanelW = 800, kPanelH = 480;
uint8_t panelFrame[kPanelW / 8 * kPanelH];
bobo::display::RefreshStats panelStats;

}  // namespace

namespace bobo::os {

BOBO_HOST_WEAK uint32_t now_ms() {
  return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - kStart).count());
}
BOBO_HOST_WEAK uint64_t now_us() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - kStart).count());
}
BOBO_HOST_WEAK uint32_t now_us32() { return static_cast<uint32_t>(now_us()); }

BOBO_HOST_WEAK void sleep_ms(uint32_t milliseconds) {
  std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}
BOBO_HOST_WEAK void sleep_ticks(Ticks ticks) { std::this_thread::sleep_for(std::chrono::milliseconds(ticks)); }
BOBO_HOST_WEAK void yield() { std::this_thread::yield(); }

BOBO_HOST_WEAK bool spawn(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle) {
  auto* t = new HostTask(spec.name, spec.stackBytes);
  if (handle) *handle = t;
  std::thread([t, entry, arg] {
    tlsTask = t;
    entry(arg);
  }).detach();
  return true;
}
BOBO_HOST_WEAK TaskHandle spawn_static(const TaskSpec& spec, void (*entry)(void*), void* arg, StackWord*,
                                       StaticTask*) {
  TaskHandle h = nullptr;
  return spawn(spec, entry, arg, &h) ? h : nullptr;
}
// A FreeRTOS task ends by deleting itself; a host thread ends here.
BOBO_HOST_WEAK void task_exit() { pthread_exit(nullptr); }
// Another task cannot be stopped from outside on the host; its thread runs on (tests fake this when needed).
BOBO_HOST_WEAK void task_delete(TaskHandle) {}
// The audio-path task calls on the host: a parked task's thread ends (task_delete cannot stop a thread here anyway), so a
// parked task always reads as suspended; the static variants allocate like the others.
BOBO_HOST_WEAK void task_suspend_self() { pthread_exit(nullptr); }
BOBO_HOST_WEAK bool task_suspended(TaskHandle) { return true; }
BOBO_HOST_WEAK bool spawn_caps(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle, uint32_t) {
  return spawn(spec, entry, arg, handle);
}
BOBO_HOST_WEAK int64_t now_us_i64() { return static_cast<int64_t>(now_us()); }
BOBO_HOST_WEAK TaskHandle current_task() { return current(); }
BOBO_HOST_WEAK const char* current_task_name() { return current()->name; }
BOBO_HOST_WEAK bool is_ui_task() { return std::strcmp(current()->name, "loopTask") == 0; }
BOBO_HOST_WEAK uint32_t stack_low_water(TaskHandle task) {
  return (task ? static_cast<HostTask*>(task) : current())->stackBytes;
}

BOBO_HOST_WEAK void notify_give(TaskHandle task) {
  auto* t = static_cast<HostTask*>(task);
  std::lock_guard<std::mutex> lk(t->m);
  ++t->notified;
  t->cv.notify_all();
}
BOBO_HOST_WEAK void notify_increment(TaskHandle task) { notify_give(task); }
BOBO_HOST_WEAK uint32_t notify_take(bool clearOnExit, Ticks wait) {
  HostTask* t = current();
  std::unique_lock<std::mutex> lk(t->m);
  if (!waitFor(lk, t->cv, wait, [&] { return t->notified != 0; })) return 0;
  const uint32_t was = t->notified;
  t->notified = clearOnExit ? 0 : was - 1;
  return was;
}

BOBO_HOST_WEAK MutexHandle mutex_create() { return new HostLock(false); }
BOBO_HOST_WEAK void mutex_destroy(MutexHandle m) { delete static_cast<HostLock*>(m); }
BOBO_HOST_WEAK bool mutex_lock(MutexHandle m, Ticks wait) { return lock(static_cast<HostLock*>(m), wait); }
BOBO_HOST_WEAK bool mutex_unlock(MutexHandle m) { return unlock(static_cast<HostLock*>(m)); }
BOBO_HOST_WEAK TaskHandle mutex_holder(MutexHandle m) {
  auto* l = static_cast<HostLock*>(m);
  std::lock_guard<std::mutex> lk(l->m);
  return l->owner;
}

BOBO_HOST_WEAK RecursiveMutexHandle rmutex_create() { return new HostLock(true); }
BOBO_HOST_WEAK void rmutex_destroy(RecursiveMutexHandle m) { delete static_cast<HostLock*>(m); }
BOBO_HOST_WEAK bool rmutex_lock(RecursiveMutexHandle m, Ticks wait) { return lock(static_cast<HostLock*>(m), wait); }
BOBO_HOST_WEAK bool rmutex_unlock(RecursiveMutexHandle m) { return unlock(static_cast<HostLock*>(m)); }
BOBO_HOST_WEAK TaskHandle rmutex_holder(RecursiveMutexHandle m) { return mutex_holder(m); }

BOBO_HOST_WEAK SemaphoreHandle sem_create_binary() { return new HostSem(1, 0); }
BOBO_HOST_WEAK SemaphoreHandle sem_create_binary_static(StaticSemaphore*) { return sem_create_binary(); }
BOBO_HOST_WEAK MutexHandle mutex_create_static(StaticMutex*) { return mutex_create(); }
BOBO_HOST_WEAK QueueHandle queue_create_static(uint32_t depth, uint32_t itemBytes, uint8_t*, StaticQueue*) {
  return queue_create(depth, itemBytes);
}
BOBO_HOST_WEAK SemaphoreHandle sem_create_counting(uint32_t max, uint32_t initial) {
  return new HostSem(max, initial);
}
BOBO_HOST_WEAK void sem_destroy(SemaphoreHandle s) { delete static_cast<HostSem*>(s); }
BOBO_HOST_WEAK bool sem_take(SemaphoreHandle s, Ticks wait) {
  auto* p = static_cast<HostSem*>(s);
  std::unique_lock<std::mutex> lk(p->m);
  if (!waitFor(lk, p->cv, wait, [&] { return p->count != 0; })) return false;
  --p->count;
  return true;
}
BOBO_HOST_WEAK bool sem_give(SemaphoreHandle s) {
  auto* p = static_cast<HostSem*>(s);
  std::lock_guard<std::mutex> lk(p->m);
  if (p->count >= p->max) return false;
  ++p->count;
  p->cv.notify_one();
  return true;
}
BOBO_HOST_WEAK bool sem_give_from_isr(SemaphoreHandle s, IsrYield* woken) {
  if (woken) *woken = 0;
  return sem_give(s);
}

BOBO_HOST_WEAK QueueHandle queue_create(uint32_t depth, uint32_t itemBytes) {
  return new HostQueue(depth, itemBytes);
}
BOBO_HOST_WEAK void queue_destroy(QueueHandle q) { delete static_cast<HostQueue*>(q); }
BOBO_HOST_WEAK bool queue_send(QueueHandle q, const void* item, Ticks wait) {
  auto* p = static_cast<HostQueue*>(q);
  std::unique_lock<std::mutex> lk(p->m);
  if (!waitFor(lk, p->cv, wait, [&] { return p->items.size() < p->depth; })) return false;
  const auto* b = static_cast<const unsigned char*>(item);
  p->items.emplace_back(b, b + p->itemBytes);
  p->cv.notify_all();
  return true;
}
BOBO_HOST_WEAK bool queue_send_from_isr(QueueHandle q, const void* item, IsrYield* woken) {
  if (woken) *woken = 0;
  return queue_send(q, item, kNoWait);
}
BOBO_HOST_WEAK bool queue_recv(QueueHandle q, void* item, Ticks wait) {
  auto* p = static_cast<HostQueue*>(q);
  std::unique_lock<std::mutex> lk(p->m);
  if (!waitFor(lk, p->cv, wait, [&] { return !p->items.empty(); })) return false;
  std::memcpy(item, p->items.front().data(), p->itemBytes);
  p->items.pop_front();
  p->cv.notify_all();
  return true;
}
BOBO_HOST_WEAK uint32_t queue_waiting(QueueHandle q) {
  auto* p = static_cast<HostQueue*>(q);
  std::lock_guard<std::mutex> lk(p->m);
  return static_cast<uint32_t>(p->items.size());
}

}  // namespace bobo::os

namespace bobo::mem {

// One plain heap: every capability is satisfied by malloc (Exec included; tests never execute from it).
BOBO_HOST_WEAK void* alloc(size_t bytes, uint32_t) { return std::malloc(bytes); }
BOBO_HOST_WEAK void* calloc(size_t count, size_t size, uint32_t) { return std::calloc(count, size); }
BOBO_HOST_WEAK void* realloc(void* ptr, size_t bytes, uint32_t) { return std::realloc(ptr, bytes); }
BOBO_HOST_WEAK void* alloc_aligned(size_t alignment, size_t bytes, uint32_t) {
  return std::aligned_alloc(alignment, (bytes + alignment - 1) / alignment * alignment);
}
BOBO_HOST_WEAK void* alloc_prefer(size_t bytes, uint32_t, uint32_t) { return std::malloc(bytes); }
BOBO_HOST_WEAK void* calloc_prefer(size_t count, size_t size, uint32_t, uint32_t) { return std::calloc(count, size); }
BOBO_HOST_WEAK void* realloc_prefer(void* ptr, size_t bytes, uint32_t, uint32_t) { return std::realloc(ptr, bytes); }
BOBO_HOST_WEAK void free(void* ptr) { std::free(ptr); }

// Statistics of an idle 8 MiB heap: plenty free, nothing fragmented.
constexpr size_t kHostHeap = 8u * 1024 * 1024;
BOBO_HOST_WEAK size_t free_size(uint32_t) { return kHostHeap; }
BOBO_HOST_WEAK size_t largest_free_block(uint32_t) { return kHostHeap; }
BOBO_HOST_WEAK size_t min_free_size(uint32_t) { return kHostHeap; }
BOBO_HOST_WEAK size_t total_size(uint32_t) { return kHostHeap; }
BOBO_HOST_WEAK HeapStats stats(uint32_t caps) {
  HeapStats s;
  s.total = total_size(caps);
  s.free = free_size(caps);
  s.largest = largest_free_block(caps);
  s.minFree = min_free_size(caps);
  return s;
}

}  // namespace bobo::mem

namespace bobo::display {

BOBO_HOST_WEAK bool begin(bool) { return true; }
BOBO_HOST_WEAK Caps caps() {
  Caps c;
  c.width = kPanelW;
  c.height = kPanelH;
  c.formats = formatBit(Format::Mono1);
  return c;
}
BOBO_HOST_WEAK FrameInfo frame(Format format) {
  FrameInfo f;
  if (format != Format::Mono1) return f;
  f.pixels = panelFrame;
  f.width = kPanelW;
  f.height = kPanelH;
  f.stride = kPanelW / 8;
  return f;
}
BOBO_HOST_WEAK bool prepare(Waveform) { return false; }
BOBO_HOST_WEAK bool submit(Waveform mode, const Rect*, size_t, bool, bool) {
  ++panelStats.seq;
  panelStats.mode = mode;
  panelStats.pixels = uint32_t(kPanelW) * kPanelH;
  return true;
}
BOBO_HOST_WEAK void waitIdle() {}
BOBO_HOST_WEAK void sleep() {}
BOBO_HOST_WEAK RefreshStats lastStats() { return panelStats; }

}  // namespace bobo::display

namespace bobo::time {

BOBO_HOST_WEAK bool utcSeconds(int64_t& out) {
  out = static_cast<int64_t>(::time(nullptr)) + utcOffset;
  return out >= kValidUtcFloor;
}
BOBO_HOST_WEAK bool setUtcSeconds(int64_t utc) {
  utcOffset = utc - static_cast<int64_t>(::time(nullptr));
  return true;
}

// The Arduino-shaped clock: the steady clock since the first call; a test with a fake clock defines these.
namespace {
const auto clockStart = std::chrono::steady_clock::now();
}  // namespace
BOBO_HOST_WEAK unsigned long millis() {
  return static_cast<unsigned long>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - clockStart).count());
}
BOBO_HOST_WEAK unsigned long micros() {
  return static_cast<unsigned long>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - clockStart).count());
}
BOBO_HOST_WEAK void delay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
BOBO_HOST_WEAK void delayMicroseconds(uint32_t us) { std::this_thread::sleep_for(std::chrono::microseconds(us)); }

}  // namespace bobo::time

namespace {

// The in-memory key-value store behind bobo::storage::kv: namespace -> key -> (type tag, bytes). Like NVS,
// a read-only open of a missing namespace is kNotFound, a typed read of a key stored with another type fails,
// and writes are visible at once (commit() has nothing left to do).
enum class KvType : uint8_t { U8, I8, U16, I16, U32, I32, U64, I64, Str, Blob };
struct KvEntry {
  KvType type;
  std::string bytes;
};
std::mutex kvMutex;
std::map<std::string, std::map<std::string, KvEntry>> kvStore;
std::map<bobo::storage::kv::Handle, std::pair<std::string, bool>> kvHandles;  // handle -> (namespace, writable)
bobo::storage::kv::Handle kvNext = 1;
constexpr bobo::storage::kv::Err kKvInvalid = 0x1107;    // ESP_ERR_NVS_INVALID_HANDLE
constexpr bobo::storage::kv::Err kKvReadOnly = 0x1104;   // ESP_ERR_NVS_READ_ONLY
constexpr bobo::storage::kv::Err kKvMismatch = 0x1103;   // ESP_ERR_NVS_TYPE_MISMATCH
constexpr bobo::storage::kv::Err kKvLength = 0x110c;     // ESP_ERR_NVS_INVALID_LENGTH

std::map<std::string, KvEntry>* kvNamespace(bobo::storage::kv::Handle h, bool write, bobo::storage::kv::Err& err) {
  const auto it = kvHandles.find(h);
  if (it == kvHandles.end()) {
    err = kKvInvalid;
    return nullptr;
  }
  if (write && !it->second.second) {
    err = kKvReadOnly;
    return nullptr;
  }
  err = bobo::storage::kv::kOk;
  return &kvStore[it->second.first];
}

template <class T>
bobo::storage::kv::Err kvGet(bobo::storage::kv::Handle h, const char* key, KvType type, T* out) {
  std::lock_guard<std::mutex> lk(kvMutex);
  bobo::storage::kv::Err err;
  auto* ns = kvNamespace(h, false, err);
  if (!ns) return err;
  const auto it = ns->find(key);
  if (it == ns->end()) return bobo::storage::kv::kNotFound;
  if (it->second.type != type) return kKvMismatch;
  std::memcpy(out, it->second.bytes.data(), sizeof(T));
  return bobo::storage::kv::kOk;
}

template <class T>
bobo::storage::kv::Err kvSet(bobo::storage::kv::Handle h, const char* key, KvType type, T value) {
  std::lock_guard<std::mutex> lk(kvMutex);
  bobo::storage::kv::Err err;
  auto* ns = kvNamespace(h, true, err);
  if (!ns) return err;
  (*ns)[key] = KvEntry{type, std::string(reinterpret_cast<const char*>(&value), sizeof(T))};
  return bobo::storage::kv::kOk;
}

bobo::storage::kv::Err kvGetBytes(bobo::storage::kv::Handle h, const char* key, KvType type, void* out,
                                  size_t* length) {
  std::lock_guard<std::mutex> lk(kvMutex);
  bobo::storage::kv::Err err;
  auto* ns = kvNamespace(h, false, err);
  if (!ns) return err;
  const auto it = ns->find(key);
  if (it == ns->end()) return bobo::storage::kv::kNotFound;
  if (it->second.type != type) return kKvMismatch;
  const size_t n = it->second.bytes.size();
  if (out == nullptr) {
    *length = n;
    return bobo::storage::kv::kOk;
  }
  if (*length < n) return kKvLength;
  std::memcpy(out, it->second.bytes.data(), n);
  *length = n;
  return bobo::storage::kv::kOk;
}

bobo::storage::kv::Err kvSetBytes(bobo::storage::kv::Handle h, const char* key, KvType type, const void* value,
                                  size_t length) {
  std::lock_guard<std::mutex> lk(kvMutex);
  bobo::storage::kv::Err err;
  auto* ns = kvNamespace(h, true, err);
  if (!ns) return err;
  (*ns)[key] = KvEntry{type, std::string(static_cast<const char*>(value), length)};
  return bobo::storage::kv::kOk;
}

}  // namespace

namespace bobo::storage::kv {

BOBO_HOST_WEAK Err open(const char* ns, Mode mode, Handle* out) {
  std::lock_guard<std::mutex> lk(kvMutex);
  if (mode == ReadOnly && kvStore.find(ns) == kvStore.end()) return kNotFound;
  if (mode == ReadWrite) kvStore[ns];
  *out = kvNext++;
  kvHandles[*out] = {ns, mode == ReadWrite};
  return kOk;
}
BOBO_HOST_WEAK void close(Handle h) {
  std::lock_guard<std::mutex> lk(kvMutex);
  kvHandles.erase(h);
}
BOBO_HOST_WEAK Err commit(Handle h) {
  std::lock_guard<std::mutex> lk(kvMutex);
  return kvHandles.count(h) ? kOk : kKvInvalid;
}
BOBO_HOST_WEAK Err get_u8(Handle h, const char* key, uint8_t* out) { return kvGet(h, key, KvType::U8, out); }
BOBO_HOST_WEAK Err get_i8(Handle h, const char* key, int8_t* out) { return kvGet(h, key, KvType::I8, out); }
BOBO_HOST_WEAK Err get_u16(Handle h, const char* key, uint16_t* out) { return kvGet(h, key, KvType::U16, out); }
BOBO_HOST_WEAK Err get_i16(Handle h, const char* key, int16_t* out) { return kvGet(h, key, KvType::I16, out); }
BOBO_HOST_WEAK Err get_u32(Handle h, const char* key, uint32_t* out) { return kvGet(h, key, KvType::U32, out); }
BOBO_HOST_WEAK Err get_i32(Handle h, const char* key, int32_t* out) { return kvGet(h, key, KvType::I32, out); }
BOBO_HOST_WEAK Err get_u64(Handle h, const char* key, uint64_t* out) { return kvGet(h, key, KvType::U64, out); }
BOBO_HOST_WEAK Err get_i64(Handle h, const char* key, int64_t* out) { return kvGet(h, key, KvType::I64, out); }
BOBO_HOST_WEAK Err set_u8(Handle h, const char* key, uint8_t v) { return kvSet(h, key, KvType::U8, v); }
BOBO_HOST_WEAK Err set_i8(Handle h, const char* key, int8_t v) { return kvSet(h, key, KvType::I8, v); }
BOBO_HOST_WEAK Err set_u16(Handle h, const char* key, uint16_t v) { return kvSet(h, key, KvType::U16, v); }
BOBO_HOST_WEAK Err set_i16(Handle h, const char* key, int16_t v) { return kvSet(h, key, KvType::I16, v); }
BOBO_HOST_WEAK Err set_u32(Handle h, const char* key, uint32_t v) { return kvSet(h, key, KvType::U32, v); }
BOBO_HOST_WEAK Err set_i32(Handle h, const char* key, int32_t v) { return kvSet(h, key, KvType::I32, v); }
BOBO_HOST_WEAK Err set_u64(Handle h, const char* key, uint64_t v) { return kvSet(h, key, KvType::U64, v); }
BOBO_HOST_WEAK Err set_i64(Handle h, const char* key, int64_t v) { return kvSet(h, key, KvType::I64, v); }
BOBO_HOST_WEAK Err get_str(Handle h, const char* key, char* out, size_t* length) {
  return kvGetBytes(h, key, KvType::Str, out, length);
}
BOBO_HOST_WEAK Err set_str(Handle h, const char* key, const char* value) {
  return kvSetBytes(h, key, KvType::Str, value, std::strlen(value) + 1);
}
BOBO_HOST_WEAK Err get_blob(Handle h, const char* key, void* out, size_t* length) {
  return kvGetBytes(h, key, KvType::Blob, out, length);
}
BOBO_HOST_WEAK Err set_blob(Handle h, const char* key, const void* value, size_t length) {
  return kvSetBytes(h, key, KvType::Blob, value, length);
}
BOBO_HOST_WEAK Err erase_key(Handle h, const char* key) {
  std::lock_guard<std::mutex> lk(kvMutex);
  Err err;
  auto* ns = kvNamespace(h, true, err);
  if (!ns) return err;
  return ns->erase(key) ? kOk : kNotFound;
}
BOBO_HOST_WEAK Err erase_all(Handle h) {
  std::lock_guard<std::mutex> lk(kvMutex);
  Err err;
  auto* ns = kvNamespace(h, true, err);
  if (!ns) return err;
  ns->clear();
  return kOk;
}
BOBO_HOST_WEAK const char* errName(Err e) {
  switch (e) {
    case kOk:
      return "ESP_OK";
    case kNotFound:
      return "ESP_ERR_NVS_NOT_FOUND";
    case kNoSpace:
      return "ESP_ERR_NVS_NOT_ENOUGH_SPACE";
    default:
      return "ESP_FAIL";
  }
}

}  // namespace bobo::storage::kv

namespace bobo::sys {

// zlib's CRC-32 (the values esp_rom_crc32_le gives on the device).
BOBO_HOST_WEAK uint32_t crc32_le(uint32_t crc, const uint8_t* buf, uint32_t len) {
  crc = ~crc;
  for (uint32_t i = 0; i < len; ++i) {
    crc ^= buf[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
BOBO_HOST_WEAK void restart() { std::abort(); }
// A roomy heap unless a test says otherwise (define these to simulate memory pressure).
BOBO_HOST_WEAK uint32_t free_heap() { return 256u * 1024u; }
BOBO_HOST_WEAK uint32_t max_alloc_heap() { return 128u * 1024u; }
// A board with 8 MB of PSRAM, mostly free, unless a test says otherwise.
BOBO_HOST_WEAK uint32_t psram_size() { return 8u * 1024u * 1024u; }
BOBO_HOST_WEAK uint32_t free_psram() { return 6u * 1024u * 1024u; }
BOBO_HOST_WEAK uint32_t max_alloc_psram() { return 4u * 1024u * 1024u; }
BOBO_HOST_WEAK uint32_t flash_size() { return 16u * 1024u * 1024u; }
BOBO_HOST_WEAK uint64_t efuse_mac() { return 0x0000a1b2c3d4e5f6ULL; }
BOBO_HOST_WEAK const char* chip_model() { return "host"; }
BOBO_HOST_WEAK uint16_t chip_revision() { return 0; }

}  // namespace bobo::sys

namespace bobo::power::host {

BOBO_HOST_WEAK int& activeConstraints() {
  static int count = 0;
  return count;
}

}  // namespace bobo::power::host

namespace {

// Two slots and the boot record, the way both device backends keep them (ESP-IDF otadata / the SiFli record).
struct OtaSim {
  std::mutex m;
  bobo::ota::Slot running = bobo::ota::Slot::A;
  bobo::ota::Slot next = bobo::ota::Slot::A;
  bobo::ota::State state[2] = {bobo::ota::kValid, bobo::ota::kUnknown};
  bool rolledBack = false;
  bool open = false;  // an Update between begin() and finish()/abort()
  size_t expect = 0;  // begin(imageSize); 0 = unknown
  size_t bytes[2] = {0, 0};
  uint32_t crc[2] = {0, 0};
  bool failVerify = false;
  size_t capacity = 0x7F0000;
};
OtaSim& otaSim() {
  static OtaSim s;
  return s;
}
int slotIndex(const bobo::ota::Slot s) { return s == bobo::ota::Slot::B ? 1 : 0; }
bobo::ota::Slot otherSlot(const bobo::ota::Slot s) {
  return s == bobo::ota::Slot::A ? bobo::ota::Slot::B : bobo::ota::Slot::A;
}

}  // namespace

namespace bobo::ota {

BOBO_HOST_WEAK Status status() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  Status s;
  s.running = o.running;
  s.next = o.next;
  s.state[0] = o.state[0];
  s.state[1] = o.state[1];
  s.rolledBack = o.rolledBack;
  return s;
}

BOBO_HOST_WEAK Error confirmRunning() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  State& st = o.state[slotIndex(o.running)];
  if (st == kPending) st = kValid;  // already valid: nothing is written
  return kOk;
}

BOBO_HOST_WEAK Error rollback() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  const Slot target = otherSlot(o.running);
  if (o.state[slotIndex(target)] != kValid) return kNoTarget;
  o.next = target;
  return kOk;
}

BOBO_HOST_WEAK void reboot() { host::reset(); }

BOBO_HOST_WEAK const char* errorName(const Error e) {
  switch (e) {
    case kOk:
      return "ESP_OK";
    case kNotConfirmed:
      return "ESP_ERR_OTA_ROLLBACK_INVALID_STATE";
    case kTooBig:
      return "ESP_ERR_INVALID_SIZE";
    case kBusy:
      return "ESP_ERR_OTA_PARTITION_CONFLICT";
    case kFlash:
      return "ESP_ERR_FLASH_OP_FAIL";
    case kVerify:
      return "ESP_ERR_OTA_VALIDATE_FAILED";
    case kSequence:
      return "ESP_ERR_INVALID_ARG";
    case kNoTarget:
      return "ESP_ERR_NOT_FOUND";
    default:
      return "ESP_FAIL";
  }
}

BOBO_HOST_WEAK Update::~Update() {
  if (open_) abort();
}

BOBO_HOST_WEAK Error Update::begin(const size_t imageSize) {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  if (open_ || o.open) return kBusy;
  if (o.state[slotIndex(o.running)] == kPending) return kNotConfirmed;  // the running image is still on trial
  if (imageSize > o.capacity) return kTooBig;
  const int t = slotIndex(otherSlot(o.running));
  o.state[t] = kInvalid;  // unbootable while it is being written
  o.bytes[t] = 0;
  o.crc[t] = 0;
  o.expect = imageSize;
  o.open = open_ = true;
  return kOk;
}

BOBO_HOST_WEAK Error Update::write(const void* data, const size_t len) {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  if (!open_) return kSequence;
  const int t = slotIndex(otherSlot(o.running));
  if (o.bytes[t] + len > o.capacity) return kTooBig;
  o.crc[t] = bobo::sys::crc32_le(o.crc[t], static_cast<const uint8_t*>(data), static_cast<uint32_t>(len));
  o.bytes[t] += len;
  return kOk;
}

BOBO_HOST_WEAK Error Update::finish() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  if (!open_) return kSequence;
  open_ = o.open = false;  // the handle is released whatever finish() returns (esp_ota_end)
  const Slot target = otherSlot(o.running);
  const int t = slotIndex(target);
  if (o.failVerify || o.bytes[t] == 0 || (o.expect && o.bytes[t] != o.expect)) {
    o.failVerify = false;
    return kVerify;  // the slot stays Invalid
  }
  o.state[t] = kNew;
  o.next = target;
  o.rolledBack = false;
  return kOk;
}

BOBO_HOST_WEAK void Update::abort() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  if (!open_) return;
  open_ = o.open = false;  // the target stays Invalid
}

BOBO_HOST_WEAK Slot Update::target() const {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  return otherSlot(o.running);
}

namespace host {

BOBO_HOST_WEAK void reset() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  o.open = false;
  State& cur = o.state[slotIndex(o.running)];
  if (cur == kPending) {
    // The image on trial never confirmed itself (crash, watchdog, power cut): it is invalid, the other boots.
    cur = kInvalid;
    o.rolledBack = true;
    o.next = otherSlot(o.running);
  }
  State& nxt = o.state[slotIndex(o.next)];
  if (nxt == kNew) {
    nxt = kPending;  // boots once on trial
  } else if (nxt != kValid && nxt != kPending) {
    o.next = o.running;  // nothing bootable there: stay
  }
  o.running = o.next;
}

BOBO_HOST_WEAK void factory() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  o.running = o.next = Slot::A;
  o.state[0] = kValid;
  o.state[1] = kUnknown;
  o.rolledBack = o.open = o.failVerify = false;
  o.expect = 0;
  o.bytes[0] = o.bytes[1] = 0;
  o.crc[0] = o.crc[1] = 0;
  o.capacity = 0x7F0000;
}

BOBO_HOST_WEAK size_t slotBytes(const Slot s) {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  return o.bytes[slotIndex(s)];
}

BOBO_HOST_WEAK uint32_t slotCrc(const Slot s) {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  return o.crc[slotIndex(s)];
}

BOBO_HOST_WEAK void failNextVerify() {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  o.failVerify = true;
}

BOBO_HOST_WEAK void setCapacity(const size_t bytes) {
  OtaSim& o = otaSim();
  std::lock_guard<std::mutex> lk(o.m);
  o.capacity = bytes;
}

}  // namespace host

}  // namespace bobo::ota

namespace bobo::appabi::host {

BOBO_HOST_WEAK uint16_t& machine() {
  static uint16_t m = 243;  // EM_RISCV, like the 4.7"
  return m;
}
BOBO_HOST_WEAK uint32_t& flagsMask() {
  static uint32_t v = 0x6;
  return v;
}
BOBO_HOST_WEAK uint32_t& flagsValue() {
  static uint32_t v = 0x2;  // ilp32f
  return v;
}
BOBO_HOST_WEAK Entry& nextEntry() {
  static Entry e = nullptr;
  return e;
}
BOBO_HOST_WEAK int& liveModules() {
  static int n = 0;
  return n;
}

}  // namespace bobo::appabi::host
