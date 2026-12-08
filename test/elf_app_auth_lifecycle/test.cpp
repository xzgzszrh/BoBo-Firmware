// Bounded, single-threaded boundary fixture. The production .cpp is a separate
// translation unit; no access-control macros or copies of its algorithms.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>

#include "activities/apps/ElfAppActivity.h"
#include "bobo_app.h"
#include "host_stubs.h"

namespace host {
int checks = 0, lockDepth = 0, finishCount = 0, updateCount = 0;
int inboxMade = 0, inboxDestroyed = 0, opens = 0, polls = 0, closes = 0, shutdowns = 0;
int queues = 0, semaphores = 0, elfLoads = 0, elfUnloads = 0, delays = 0;
int forcedDeletes = 0, selfDeletes = 0, openError = 0, pollResult = 4;
bool failInboxAllocation = false, backPressed = false;
uint32_t now = 1000;
std::vector<std::string> trace;
std::function<int(int, char**)> appEntry;
std::function<void()> onInboxDestroy, onDelay, onDelete;
struct Task {
  void (*entry)(void*);
  void* arg;
  bool stopped = false;
};
std::vector<std::unique_ptr<Task>> tasks;
Task* executing = nullptr;

void check(bool condition, const char* expression, const char* file, int line) {
  ++checks;
  if (condition) return;
  std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
  for (const auto& event : trace) std::fprintf(stderr, "  %s\n", event.c_str());
  std::exit(1);
}
void record(const std::string& event) { trace.push_back(event); }
void log(const char* format, ...) {
  // Do not emulate production logging or expose credentials. Only mark the
  // fixed return-stage format for ordering assertions.
  if (std::strstr(format, "app_main returned")) record("task.return_log");
}
size_t position(const std::string& event) {
  auto it = std::find(trace.begin(), trace.end(), event);
  CHECK(it != trace.end());
  return static_cast<size_t>(it - trace.begin());
}
void before(const std::string& first, const std::string& second) { CHECK(position(first) < position(second)); }
void noResources() {
  CHECK(lockDepth == 0);
  CHECK(inboxMade == inboxDestroyed);
  CHECK(queues == 0 && semaphores == 0);
  CHECK(elfLoads == elfUnloads);
  CHECK(ElfAppActivity::current() == nullptr);
}
void reset() {
  noResources();
  tasks.clear();
  executing = nullptr;
  trace.clear();
  appEntry = {};
  onInboxDestroy = onDelay = onDelete = {};
  finishCount = updateCount = inboxMade = inboxDestroyed = opens = polls = closes = shutdowns = 0;
  elfLoads = elfUnloads = delays = forcedDeletes = selfDeletes = openError = 0;
  pollResult = 4;
  failInboxAllocation = backPressed = false;
  now = 1000;
}
Task& onlyTask() {
  CHECK(tasks.size() == 1);
  return *tasks.front();
}
void run(Task& task) {
  CHECK(!task.stopped && executing == nullptr);
  executing = &task;
  task.entry(task.arg);  // Actual private taskMain captured by xTaskCreate.
  CHECK(task.stopped);
  executing = nullptr;
}
int elfEntry(int argc, char** argv) {
  CHECK(appEntry != nullptr);
  CHECK(argc == 2 && argv && argv[0] && argv[1] && argv[2] == nullptr);
  CHECK(std::string(argv[1]) == apps::appDir(argv[0]));
  return appEntry(argc, argv);
}
}  // namespace host

struct Queue {
  size_t limit, size;
  std::deque<std::vector<unsigned char>> messages;
};
struct Semaphore {
  bool available = false;
};
QueueHandle_t xQueueCreate(UBaseType_t count, UBaseType_t size) {
  CHECK(count == 16 && size == sizeof(ElfAppActivity::Event));
  ++host::queues;
  return new Queue{count, size, {}};
}
BaseType_t xQueueSend(QueueHandle_t queue, const void* value, TickType_t wait) {
  CHECK(queue && value && wait == 0);
  auto& q = *static_cast<Queue*>(queue);
  if (q.messages.size() == q.limit) return 0;
  const auto* bytes = static_cast<const unsigned char*>(value);
  q.messages.emplace_back(bytes, bytes + q.size);
  return pdTRUE;
}
BaseType_t xQueueReceive(QueueHandle_t queue, void* value, TickType_t) {
  CHECK(queue && value && host::lockDepth == 0);
  auto& q = *static_cast<Queue*>(queue);
  if (q.messages.empty()) return 0;
  std::memcpy(value, q.messages.front().data(), q.size);
  q.messages.pop_front();
  return pdTRUE;
}
void vQueueDelete(QueueHandle_t queue) {
  CHECK(queue);
  delete static_cast<Queue*>(queue);
  --host::queues;
  host::record("queue.delete");
}
SemaphoreHandle_t xSemaphoreCreateBinary() {
  ++host::semaphores;
  return new Semaphore;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore) {
  CHECK(semaphore);
  static_cast<Semaphore*>(semaphore)->available = true;
  return pdTRUE;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t) {
  CHECK(semaphore && host::lockDepth == 0);
  auto& value = static_cast<Semaphore*>(semaphore)->available;
  const bool taken = value;
  value = false;
  return taken ? pdTRUE : 0;
}
void vSemaphoreDelete(SemaphoreHandle_t semaphore) {
  CHECK(semaphore);
  delete static_cast<Semaphore*>(semaphore);
  --host::semaphores;
  host::record("semaphore.delete");
}
BaseType_t xTaskCreatePinnedToCore(void (*entry)(void*), const char* name, uint32_t stack, void* arg,
                                   UBaseType_t priority, TaskHandle_t* out, int core) {
  CHECK(entry && arg && out && std::strcmp(name, "elf_app") == 0);
  CHECK(stack == 12 * 1024 && priority == 1 && core == 1);
  host::tasks.push_back(std::make_unique<host::Task>(host::Task{entry, arg}));
  *out = host::tasks.back().get();
  host::record("task.create");
  return pdPASS;
}
void vTaskDelete(TaskHandle_t handle) {
  auto* task = handle ? static_cast<host::Task*>(handle) : host::executing;
  CHECK(task && !task->stopped);
  task->stopped = true;  // RTOS delete completion is the stubbed boundary contract.
  if (handle) {
    ++host::forcedDeletes;
    host::record("task.force_delete");
  } else {
    ++host::selfDeletes;
    host::record("task.self_delete");
  }
  if (host::onDelete) host::onDelete();
}
void vTaskDelay(TickType_t ticks) {
  CHECK(ticks == 20);
  ++host::delays;
  host::now += ticks;
  if (host::onDelay) host::onDelay();
}
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 2048; }
uint32_t millis() { return host::now; }
StorageStub Storage;
bool StorageStub::openFileForRead(const char* tag, const std::string& path, HalFile&) {
  CHECK(host::lockDepth == 0 && std::strcmp(tag, "APPS") == 0);
  CHECK(path.ends_with("/app.elf"));
  host::record("file.open");
  return true;
}
int HalFile::read(void* out, size_t size) {
  CHECK(host::lockDepth == 0 && out && size == 64);
  std::memset(out, 0, size);
  return static_cast<int>(size);
}
void* heap_caps_malloc(size_t size, unsigned flags) {
  CHECK(size == 64 && flags == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  return std::malloc(size);
}
void heap_caps_free(void* ptr) { std::free(ptr); }
size_t heap_caps_get_free_size(unsigned) { return 1024 * 1024; }
int esp_elf_init(esp_elf_t* elf) {
  CHECK(elf);
  return 0;
}
int esp_elf_relocate(esp_elf_t* elf, const uint8_t* image) {
  CHECK(elf && image);
  elf->entry = host::elfEntry;
  ++host::elfLoads;
  host::record("elf.load");
  return 0;
}
void esp_elf_deinit(esp_elf_t* elf) {
  CHECK(elf);
  ++host::elfUnloads;
  host::record("elf.unload");
}
namespace apps {
std::string appDir(const std::string& id) { return "/mock/apps/" + id; }
std::string appFile(const std::string& id, const char* file) { return appDir(id) + "/" + file; }
void* AuthInbox::operator new(size_t size, const std::nothrow_t&) noexcept {
  CHECK(host::lockDepth == 0);
  host::record("inbox.allocate");
  return host::failInboxAllocation ? nullptr : ::operator new(size, std::nothrow);
}
void AuthInbox::operator delete(void* ptr) noexcept { ::operator delete(ptr); }
AuthInbox::AuthInbox() : id(++host::inboxMade) { host::record("inbox.construct"); }
AuthInbox::~AuthInbox() {
  host::record("inbox.destroy");
  ++host::inboxDestroyed;
  if (host::onInboxDestroy) host::onInboxDestroy();
}
int AuthInbox::open(const char* state, char* redirect, size_t cap) {
  CHECK(host::lockDepth == 0 && state && std::strcmp(state, "fixture-state") == 0);
  CHECK(redirect && cap > std::strlen("http://homeassistant.local:8123") && redirect[0] == '\0');
  ++host::opens;
  host::record("inbox.open");
  if (host::openError) return host::openError;
  std::strcpy(redirect, "http://homeassistant.local:8123");
  active = id + 100;
  return active;
}
int AuthInbox::poll(int handle, char* code, size_t cap) {
  CHECK(host::lockDepth == 0);
  CHECK(code && cap >= 5 && code[0] == '\0');
  ++host::polls;
  host::record("inbox.poll");
  if (handle != active || active == 0) return BOBO_AUTH_ERR_INVALID;
  if (host::pollResult > 0) std::strcpy(code, "code");
  return host::pollResult;
}
void AuthInbox::close(int handle) {
  CHECK(host::lockDepth == 0);
  ++host::closes;
  host::record("inbox.close");
  if (handle == active) active = 0;
}
void AuthInbox::shutdown() {
  CHECK(host::lockDepth == 0);
  ++host::shutdowns;
  host::record("inbox.shutdown");
  active = 0;
}
}  // namespace apps

namespace {
using namespace host;
GfxRenderer renderer;
MappedInputManager input;
int openInbox(ElfAppActivity& app) {
  char redirect[64] = "old-output";
  const int handle = app.authInboxOpen("fixture-state", redirect, sizeof(redirect));
  CHECK(handle > 0);
  CHECK(std::strcmp(redirect, "http://homeassistant.local:8123") == 0);
  return handle;
}
void testEmptyInbox() {
  reset();
  ElfAppActivity app(renderer, input, "empty");
  char code[] = "old";
  app.beginFrame();
  app.beginFrame();
  CHECK(lockDepth == 1);
  CHECK(app.authInboxPoll(123, code, sizeof(code)) == BOBO_AUTH_ERR_INVALID);
  CHECK(code[0] == '\0' && lockDepth == 0 && polls == 0 && inboxMade == 0);
  app.beginFrame();
  app.authInboxClose(123);
  CHECK(lockDepth == 0 && closes == 0 && inboxMade == 0);
  app.beginFrame();
  CHECK(app.authInboxPoll(123, nullptr, 0) == BOBO_AUTH_ERR_INVALID);
  CHECK(lockDepth == 0);
  char guard = 'G';
  CHECK(app.authInboxPoll(123, &guard, 0) == BOBO_AUTH_ERR_INVALID && guard == 'G');
}
void testFrameReleaseAndForwarding() {
  reset();
  ElfAppActivity app(renderer, input, "frames");
  app.beginFrame();
  const int handle = openInbox(app);
  CHECK(lockDepth == 0);
  before("frame.release", "inbox.allocate");
  before("frame.release", "inbox.open");
  char code[16] = "old-code";
  trace.clear();
  app.beginFrame();
  CHECK(app.authInboxPoll(handle, code, sizeof(code)) == 4);
  CHECK(std::strcmp(code, "code") == 0);
  before("frame.release", "inbox.poll");
  const int results[] = {0, BOBO_AUTH_ERR_EXPIRED, BOBO_AUTH_ERR_NETWORK};
  for (const int result : results) {
    pollResult = result;
    std::strcpy(code, "old-code");
    app.beginFrame();
    CHECK(app.authInboxPoll(handle, code, sizeof(code)) == result);
    CHECK(code[0] == '\0' && lockDepth == 0);
  }
  trace.clear();
  app.beginFrame();
  app.authInboxClose(handle);
  before("frame.release", "inbox.close");
  CHECK(app.authInboxPoll(handle, code, sizeof(code)) == BOBO_AUTH_ERR_INVALID);
  char redirect[64] = "old-output";
  openError = BOBO_AUTH_ERR_CONFLICT;
  app.beginFrame();
  CHECK(app.authInboxOpen("fixture-state", redirect, sizeof(redirect)) == BOBO_AUTH_ERR_CONFLICT);
  CHECK(redirect[0] == '\0' && lockDepth == 0 && inboxMade == 1);
}
void testPrivateInstances() {
  reset();
  ElfAppActivity first(renderer, input, "first"), second(renderer, input, "second");
  // No global current activity is needed: each method uses its receiver.
  CHECK(ElfAppActivity::current() == nullptr);
  const int a = openInbox(first), b = openInbox(second);
  CHECK(a != b && inboxMade == 2);
  char code[16] = {};
  CHECK(first.authInboxPoll(b, code, sizeof(code)) == BOBO_AUTH_ERR_INVALID);
  CHECK(second.authInboxPoll(a, code, sizeof(code)) == BOBO_AUTH_ERR_INVALID);
  CHECK(first.authInboxPoll(a, code, sizeof(code)) == 4);
  CHECK(second.authInboxPoll(b, code, sizeof(code)) == 4);
  first.authInboxClose(a);
  CHECK(first.authInboxPoll(a, code, sizeof(code)) == BOBO_AUTH_ERR_INVALID);
  CHECK(second.authInboxPoll(b, code, sizeof(code)) == 4);
}
void testAllocationFailure() {
  reset();
  ElfAppActivity app(renderer, input, "allocation");
  failInboxAllocation = true;
  char redirect[64] = "old-output";
  app.beginFrame();
  CHECK(app.authInboxOpen("fixture-state", redirect, sizeof(redirect)) == BOBO_AUTH_ERR_INTERNAL);
  CHECK(lockDepth == 0 && redirect[0] == '\0' && inboxMade == 0 && opens == 0);
  before("frame.release", "inbox.allocate");
  CHECK(app.authInboxOpen("fixture-state", nullptr, 0) == BOBO_AUTH_ERR_INTERNAL);
  char guard = 'G';
  CHECK(app.authInboxOpen("fixture-state", &guard, 0) == BOBO_AUTH_ERR_INTERNAL && guard == 'G');
  failInboxAllocation = false;
  openInbox(app);  // A failed allocation leaves the instance retryable.
  CHECK(inboxMade == 1 && opens == 1);
}
void testExitRequested() {
  reset();
  ElfAppActivity app(renderer, input, "exit-request");
  app.onEnter();
  CHECK(ElfAppActivity::current() == &app);
  const int handle = openInbox(app);
  // Drive the real long-Back path; do not write private atomic flags.
  backPressed = true;
  app.loop();
  now += 1501;
  app.loop();
  backPressed = false;
  char redirect[64] = "old-output";
  app.beginFrame();
  CHECK(app.authInboxOpen("fixture-state", redirect, sizeof(redirect)) == BOBO_AUTH_ERR_INVALID);
  CHECK(redirect[0] == '\0' && lockDepth == 0 && opens == 1 && inboxMade == 1);
  char code[16] = "old-code";
  trace.clear();
  app.beginFrame();
  CHECK(app.authInboxPoll(handle, code, sizeof(code)) == BOBO_AUTH_ERR_INVALID);
  CHECK(code[0] == '\0' && polls == 0 && shutdowns == 1);
  before("frame.release", "inbox.shutdown");
  app.beginFrame();
  app.authInboxClose(handle);
  CHECK(lockDepth == 0 && closes == 1);
  ElfAppActivity::Event event{};
  CHECK(app.waitEvent(event, 0) && event.type == BOBO_EV_EXIT);
  app.onExit();
  CHECK(forcedDeletes == 1 && inboxDestroyed == 1);
  // Rejection also holds after cleanup and must not allocate a replacement.
  app.beginFrame();
  std::strcpy(redirect, "old-output");
  CHECK(app.authInboxOpen("fixture-state", redirect, sizeof(redirect)) == BOBO_AUTH_ERR_INVALID);
  CHECK(redirect[0] == '\0' && lockDepth == 0 && inboxMade == 1);
  app.beginFrame();
  CHECK(app.authInboxPoll(handle, nullptr, 0) == BOBO_AUTH_ERR_INVALID);
  CHECK(lockDepth == 0 && shutdowns == 1);
}
void testNormalReturn() {
  reset();
  ElfAppActivity app(renderer, input, "normal");
  app.onEnter();
  auto& task = onlyTask();
  CHECK(task.arg == &app);
  onInboxDestroy = [&] {
    CHECK(lockDepth == 0 && !task.stopped);
    // loop() finishes iff task_ exists and running_ is false. No input events
    // are configured, so this is a public observation of the ordering.
    app.loop();
    CHECK(finishCount == 0);
  };
  onDelete = [&] {
    CHECK(inboxDestroyed == 1 && lockDepth == 0);
    app.loop();
    CHECK(finishCount == 1);
  };
  appEntry = [&](int, char**) {
    openInbox(app);
    app.beginFrame();  // taskMain must release this on ordinary return too.
    record("entry.return");
    return 7;
  };
  run(task);
  CHECK(selfDeletes == 1 && forcedDeletes == 0 && inboxDestroyed == 1);
  before("entry.return", "frame.release");
  before("frame.release", "inbox.destroy");
  before("inbox.destroy", "task.return_log");
  before("task.return_log", "task.self_delete");
  CHECK(elfUnloads == 0);
  app.onExit();
  CHECK(elfUnloads == 1 && delays == 0);
  before("task.self_delete", "elf.unload");
}
void testGracefulExit() {
  reset();
  ElfAppActivity app(renderer, input, "graceful");
  app.onEnter();
  auto& task = onlyTask();
  openInbox(app);
  appEntry = [&](int, char**) {
    ElfAppActivity::Event event{};
    CHECK(app.waitEvent(event, 0) && event.type == BOBO_EV_EXIT);
    return 0;
  };
  onInboxDestroy = [&] { CHECK(!task.stopped && elfUnloads == 0); };
  onDelay = [&] {
    CHECK(delays == 1);
    run(task);
  };
  app.onExit();
  CHECK(delays == 1 && selfDeletes == 1 && forcedDeletes == 0);
  CHECK(inboxDestroyed == 1 && elfUnloads == 1);
  before("inbox.destroy", "task.self_delete");
  before("task.self_delete", "elf.unload");
  before("elf.unload", "queue.delete");
}
void testForcedExit() {
  reset();
  ElfAppActivity app(renderer, input, "forced");
  app.onEnter();
  auto& task = onlyTask();
  openInbox(app);
  onDelay = [&] { CHECK(!task.stopped && inboxDestroyed == 0 && elfUnloads == 0); };
  onDelete = [&] { CHECK(task.stopped && inboxDestroyed == 0 && elfUnloads == 0); };
  onInboxDestroy = [&] { CHECK(task.stopped && forcedDeletes == 1 && elfUnloads == 0); };
  app.onExit();
  CHECK(delays == 150 && forcedDeletes == 1 && selfDeletes == 0);
  CHECK(inboxDestroyed == 1 && elfUnloads == 1);
  before("task.force_delete", "inbox.destroy");
  before("inbox.destroy", "elf.unload");
  before("elf.unload", "queue.delete");
}
void testHeldFrameDefersCleanup() {
  reset();
  ElfAppActivity app(renderer, input, "held-frame");
  app.onEnter();
  auto& task = onlyTask();
  openInbox(app);
  app.beginFrame();
  app.onExit();
  CHECK(delays == 150 && !task.stopped && forcedDeletes == 0);
  CHECK(lockDepth == 1 && inboxDestroyed == 0 && elfUnloads == 0);
  // Deliberately let the captured task finish BEFORE destroying its owner.
  // A separate diagnostic below covers the unsafe destruction sequence.
  appEntry = [](int, char**) { return 0; };
  run(task);
  CHECK(lockDepth == 0 && inboxDestroyed == 1 && selfDeletes == 1);
  CHECK(elfUnloads == 0);
}
int probeHeldFrameDestruction() {
  reset();
  auto app = std::make_unique<ElfAppActivity>(renderer, input, "held-frame-probe");
  app->onEnter();
  auto& task = onlyTask();
  openInbox(*app);
  app->beginFrame();
  app->onExit();
  CHECK(!task.stopped && forcedDeletes == 0 && inboxDestroyed == 0 && elfUnloads == 0);
  app.reset();
  // The simulated task is never resumed through its now-dangling argument.
  // This observes resource ordering, NOT an actual concurrent UAF or race.
  const bool risk = !task.stopped && inboxDestroyed == 1 && elfUnloads == 1;
  noResources();
  if (risk) {
    std::puts(
        "BASELINE RISK REPRODUCED: onExit with a held frame leaves the task alive; owner destruction still unloads ELF "
        "and destroys its inbox.");
    std::puts(
        "Boundary-ordering observation only; no real FreeRTOS task or ActivityManager destruction schedule was "
        "exercised.");
    return 2;
  }
  std::puts("Held-frame destruction diagnostic: baseline ordering risk not reproduced.");
  return 0;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "--probe-held-frame-destruction") == 0) return probeHeldFrameDestruction();
  CHECK(argc == 1);
  struct Test {
    const char* name;
    void (*run)();
  };
  const Test tests[] = {
      {"empty inbox and nullable outputs", testEmptyInbox},
      {"Open/Poll/Close release frames and forward results", testFrameReleaseAndForwarding},
      {"per-activity private inbox instances", testPrivateInstances},
      {"real makeUniqueNoThrow allocation-failure branch", testAllocationFailure},
      {"exitRequested rejects Open/Poll and shuts down", testExitRequested},
      {"real taskMain clears frame/inbox before running=false", testNormalReturn},
      {"onExit cooperative completion", testGracefulExit},
      {"onExit cleanup follows confirmed forced task deletion", testForcedExit},
      {"onExit keeps inbox/ELF if a held frame prevents stop", testHeldFrameDefersCleanup},
  };
  for (const auto& test : tests) {
    test.run();
    noResources();
    std::printf("PASS %s\n", test.name);
  }
  std::printf("ElfAppActivity lifecycle: %zu cases, %d checks, 0 failures\n", std::size(tests), checks);
  std::puts(
      "Real production cpp/header/Memory.h; mock RTOS, display, Storage, ELF loader and AuthInbox. No network, serial "
      "or device control.");
  return 0;
}
