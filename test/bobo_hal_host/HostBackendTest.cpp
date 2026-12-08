// bobo-hal host backend self-test: the defaults in lib/bobo-hal/host/bobo_hal_host.cpp behave like the
// firmware's FreeRTOS / heap_caps calls where host tests rely on them.
//   g++ -std=c++17 -Wall -Wextra -Werror -pedantic -pthread -I lib/bobo-hal/include -I lib/bobo-hal/host
//       test/bobo_hal_host/HostBackendTest.cpp lib/bobo-hal/host/bobo_hal_host.cpp -o /tmp/hal && /tmp/hal
#include <bobo/display.h>
#include <bobo/kv.h>
#include <bobo/log.h>
#include <bobo/mem.h>
#include <bobo/os.h>
#include <bobo/sys.h>
#include <bobo/time.h>

#include <atomic>
#include <type_traits>
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);      \
      ++failures;                                                   \
    }                                                               \
  } while (0)

namespace {
std::atomic<int> ran{0};
bobo::os::TaskHandle mainTask = nullptr;
bobo::os::SemaphoreHandle done = nullptr;
bobo::os::QueueHandle queue = nullptr;

void worker(void* arg) {
  CHECK(std::strcmp(bobo::os::current_task_name(), "worker") == 0);
  ran = *static_cast<int*>(arg);
  int v = 42;
  CHECK(bobo::os::queue_send(queue, &v, bobo::os::kForever));
  bobo::os::notify_give(mainTask);
  bobo::os::notify_increment(mainTask);
  CHECK(bobo::os::sem_give(done));
  bobo::os::task_exit();
}
}  // namespace

// bobo::storage on the host forwards to the test's own card object `Storage` (normally its HalStorage.h stub),
// looking a member up only when it is called.
class HalFile {
 public:
  bool isOpen = false;
  explicit operator bool() const { return isOpen; }
};
struct FakeCard {
  int existsCalls = 0;
  bool exists(const char* path) {
    ++existsCalls;
    return std::strcmp(path, "/x") == 0;
  }
  HalFile open(const char* path, int) { return HalFile{std::strcmp(path, "/x") == 0}; }
  static uint32_t changeCount() { return 7; }
} Storage;
#include <bobo/storage.h>

int main() {
  // values the firmware relies on: 1 tick = 1 ms, ESP32 capability bits
  static_assert(bobo::os::ms(1000) == 1000, "1 kHz ticks");
  static_assert(bobo::mem::Psram == (1u << 10) && bobo::mem::Internal == (1u << 11) && bobo::mem::Byte == (1u << 2),
                "MALLOC_CAP_* values");

  const uint32_t t0 = bobo::os::now_ms();
  bobo::os::sleep_ms(20);
  CHECK(bobo::os::now_ms() - t0 >= 20);
  bobo::time::Stopwatch sw;
  bobo::os::sleep_ticks(bobo::os::ms(5));
  CHECK(sw.elapsedMs() >= 5);

  mainTask = bobo::os::current_task();
  CHECK(std::strcmp(bobo::os::current_task_name(), "main") == 0);
  done = bobo::os::sem_create_binary();
  queue = bobo::os::queue_create(2, sizeof(int));
  CHECK(!bobo::os::sem_take(done, bobo::os::kNoWait));
  int arg = 7;
  bobo::os::TaskHandle h = nullptr;
  CHECK(bobo::os::spawn({"worker", 4096, 1, bobo::os::Core::Background}, worker, &arg, &h));
  CHECK(h != nullptr);
  CHECK(bobo::os::sem_take(done, bobo::os::ms(2000)));
  CHECK(ran == 7);
  int got = 0;
  CHECK(bobo::os::queue_recv(queue, &got, bobo::os::ms(100)) && got == 42);
  CHECK(bobo::os::queue_waiting(queue) == 0);
  CHECK(bobo::os::notify_take(false, bobo::os::ms(100)) == 2);  // count 2 -> 1
  CHECK(bobo::os::notify_take(true, bobo::os::ms(100)) == 1);   // cleared
  CHECK(bobo::os::notify_take(true, bobo::os::ms(10)) == 0);    // timeout

  bobo::os::MutexHandle m = bobo::os::mutex_create();
  {
    bobo::os::LockGuard g(m);
    CHECK(bobo::os::mutex_holder(m) == mainTask);
  }
  CHECK(bobo::os::mutex_holder(m) == nullptr);
  bobo::os::mutex_destroy(m);
  bobo::os::RecursiveMutexHandle r = bobo::os::rmutex_create();
  CHECK(bobo::os::rmutex_lock(r) && bobo::os::rmutex_lock(r, bobo::os::kNoWait));
  CHECK(bobo::os::rmutex_unlock(r) && bobo::os::rmutex_holder(r) == mainTask && bobo::os::rmutex_unlock(r));
  CHECK(bobo::os::rmutex_holder(r) == nullptr);
  bobo::os::rmutex_destroy(r);
  bobo::os::SemaphoreHandle c = bobo::os::sem_create_counting(2, 1);
  CHECK(bobo::os::sem_give(c) && !bobo::os::sem_give(c));  // max 2
  CHECK(bobo::os::sem_take(c, bobo::os::kNoWait) && bobo::os::sem_take(c, bobo::os::kNoWait));
  CHECK(!bobo::os::sem_take(c, bobo::os::ms(5)));
  bobo::os::sem_destroy(c);

  void* p = bobo::mem::alloc(100, bobo::mem::Psram | bobo::mem::Byte);
  CHECK(p != nullptr);
  p = bobo::mem::realloc(p, 200, bobo::mem::Psram);
  CHECK(p != nullptr);
  bobo::mem::free(p);
  void* a = bobo::mem::alloc_aligned(64, 100, bobo::mem::Internal);
  CHECK(a != nullptr && reinterpret_cast<uintptr_t>(a) % 64 == 0);
  bobo::mem::free(a);
  const bobo::mem::HeapStats s = bobo::mem::stats(bobo::mem::Internal);
  CHECK(s.total >= s.free && s.free >= s.largest && s.largest > 0);

  int64_t utc = 0;
  CHECK(bobo::time::setUtcSeconds(1767225600));  // 2026-01-01
  CHECK(bobo::time::utcSeconds(utc) && utc >= 1767225600 && utc < 1767225600 + 60);
  CHECK(bobo::time::setUtcSeconds(1000));
  CHECK(!bobo::time::utcSeconds(utc));  // before 2025: "never set"

  // display: the in-memory panel
  CHECK(bobo::display::begin());
  const bobo::display::Caps caps = bobo::display::caps();
  CHECK(caps.formats == bobo::display::formatBit(bobo::display::Format::Mono1));
  const bobo::display::FrameInfo f = bobo::display::frame(bobo::display::Format::Mono1);
  CHECK(f.pixels != nullptr && f.width == caps.width && f.stride == caps.width / 8u);
  CHECK(bobo::display::frame(bobo::display::Format::Gray4).pixels == nullptr);
  const bobo::display::Rect dirty{0, 0, 8, 8};
  CHECK(bobo::display::submit(bobo::display::Waveform::Fast, &dirty, 1));
  CHECK(bobo::display::submit(bobo::display::Waveform::Full));
  CHECK(bobo::display::lastStats().seq == 2 && bobo::display::lastStats().mode == bobo::display::Waveform::Full);
  CHECK(bobo::display::lastStats().scanMs == bobo::display::kNotMeasured);

  // kv: the in-memory store (NVS semantics)
  {
    namespace kv = bobo::storage::kv;
    kv::Handle h = 0;
    CHECK(kv::open("t", kv::ReadOnly, &h) == kv::kNotFound);  // no such namespace yet
    CHECK(kv::open("t", kv::ReadWrite, &h) == kv::kOk);
    uint8_t u8 = 0;
    uint32_t u32 = 0;
    CHECK(kv::get_u8(h, "a", &u8) == kv::kNotFound);
    CHECK(kv::set_u8(h, "a", 5) == kv::kOk && kv::commit(h) == kv::kOk);
    CHECK(kv::get_u8(h, "a", &u8) == kv::kOk && u8 == 5);
    CHECK(kv::get_u32(h, "a", &u32) != kv::kOk);  // stored as u8
    CHECK(kv::set_str(h, "s", "hi") == kv::kOk);
    size_t n = 0;
    char buf[8] = {};
    CHECK(kv::get_str(h, "s", nullptr, &n) == kv::kOk && n == 3);
    n = sizeof(buf);
    CHECK(kv::get_str(h, "s", buf, &n) == kv::kOk && std::strcmp(buf, "hi") == 0);
    const char blob[3] = {1, 2, 3};
    CHECK(kv::set_blob(h, "b", blob, sizeof(blob)) == kv::kOk);
    n = 2;
    CHECK(kv::get_blob(h, "b", buf, &n) != kv::kOk);  // too small
    n = 3;
    CHECK(kv::get_blob(h, "b", buf, &n) == kv::kOk && n == 3 && buf[2] == 3);
    CHECK(kv::erase_key(h, "a") == kv::kOk && kv::get_u8(h, "a", &u8) == kv::kNotFound);
    kv::close(h);
    CHECK(kv::open("t", kv::ReadOnly, &h) == kv::kOk);
    CHECK(kv::set_u8(h, "a", 1) != kv::kOk);  // read-only handle
    CHECK(kv::get_blob(h, "b", nullptr, &n) == kv::kOk && n == 3);
    kv::close(h);
    CHECK(kv::open("t", kv::ReadWrite, &h) == kv::kOk && kv::erase_all(h) == kv::kOk);
    CHECK(kv::get_str(h, "s", nullptr, &n) == kv::kNotFound);
    kv::close(h);
    CHECK(std::strcmp(kv::errName(kv::kNotFound), "ESP_ERR_NVS_NOT_FOUND") == 0);
  }

  // sys: zlib CRC-32 values (crc32 of the nine digits 1..9 = 0xCBF43926)
  CHECK(bobo::sys::crc32_le(0, reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);

  // storage: forwarded to Storage
  CHECK(bobo::storage::exists("/x") && !bobo::storage::exists("/y") && Storage.existsCalls == 2);
  CHECK(static_cast<bool>(bobo::storage::open("/x", 0)) && !bobo::storage::open("/y", 0));
  CHECK(bobo::storage::changeCount() == 7);
  static_assert(std::is_same_v<bobo::storage::File, HalFile>, "File is the test's HalFile");

  LOG_ERR("TEST", "compiled out without ENABLE_SERIAL_LOG %d", failures);
  std::printf("bobo-hal host backend: %s\n", failures ? "FAIL" : "PASS");
  return failures ? 1 : 0;
}
