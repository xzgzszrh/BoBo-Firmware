#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <variant>

using BaseType_t = int;
using UBaseType_t = unsigned;
using TickType_t = uint32_t;
using TaskHandle_t = void*;
using QueueHandle_t = void*;
using SemaphoreHandle_t = void*;
constexpr int pdPASS = 1, pdTRUE = 1;
constexpr TickType_t portMAX_DELAY = UINT32_MAX;
constexpr TickType_t pdMS_TO_TICKS(uint32_t value) { return value; }
QueueHandle_t xQueueCreate(UBaseType_t count, UBaseType_t size);
BaseType_t xQueueSend(QueueHandle_t queue, const void* value, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void* value, TickType_t wait);
void vQueueDelete(QueueHandle_t queue);
SemaphoreHandle_t xSemaphoreCreateBinary();
BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore);
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t wait);
void vSemaphoreDelete(SemaphoreHandle_t semaphore);
BaseType_t xTaskCreatePinnedToCore(void (*entry)(void*), const char* name, uint32_t stack, void* arg,
                                   UBaseType_t priority, TaskHandle_t* out, int core);
void vTaskDelete(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task);
uint32_t millis();

namespace host {
void check(bool condition, const char* expression, const char* file, int line);
void record(const std::string& event);
void log(const char* format, ...);
extern int lockDepth, finishCount, updateCount;
extern bool failInboxAllocation, backPressed;
extern uint32_t now;
}  // namespace host
#define CHECK(expression) ::host::check(static_cast<bool>(expression), #expression, __FILE__, __LINE__)
#define LOG_INF(tag, format, ...) ::host::log(format __VA_OPT__(, ) __VA_ARGS__)
#define LOG_ERR(tag, format, ...) ::host::log(format __VA_OPT__(, ) __VA_ARGS__)

class RenderLock {
 public:
  RenderLock() {
    ++host::lockDepth;
    host::record("frame.acquire");
  }
  ~RenderLock() {
    --host::lockDepth;
    host::record("frame.release");
  }
  RenderLock(const RenderLock&) = delete;
  RenderLock& operator=(const RenderLock&) = delete;
};
struct Rect {
  int x, y, w, h;
};
namespace HalDisplay {
constexpr int FAST_REFRESH = 0;
}
class GfxRenderer {
 public:
  void clearScreen() {}
  int getScreenWidth() const { return 480; }
  int getScreenHeight() const { return 800; }
  void drawCenteredText(int, int, const char*) {}
  void displayBuffer(int) {}
};
class MappedInputManager {
 public:
  enum class Button { Back, Confirm, Left, Right, Up, Down };
  enum class SwipeDir { None, Left, Right, Up, Down };
  bool wasReleased(Button) const { return false; }
  bool wasScreenTapped(int&, int&) const { return false; }
  bool wasScreenLongPress(int&, int&) const { return false; }
  bool isPressed(Button button) const { return button == Button::Back && host::backPressed; }
  SwipeDir wasSwipe() const { return SwipeDir::None; }
};
struct KeyboardResult {
  std::string text;
};
struct ActivityResult {
  bool isCancelled = true;
  std::variant<KeyboardResult> data;
};
class Activity {
 protected:
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;

 public:
  Activity(std::string, GfxRenderer& renderer, MappedInputManager& input) : renderer(renderer), mappedInput(input) {}
  virtual ~Activity() = default;
  virtual void onEnter() { host::record("activity.enter"); }
  virtual void onExit() { host::record("activity.exit"); }
  virtual void loop() {}
  virtual void render(RenderLock&&) {}
  void requestUpdate() { ++host::updateCount; }
  static void finish() {
    ++host::finishCount;
    host::record("activity.finish");
  }
  void startActivityForResult(std::unique_ptr<Activity>, std::function<void(const ActivityResult&)>) {
    CHECK(false);  // Keyboard flow is deliberately outside this bounded fixture.
  }
};
enum class InputType { Password, Text };
class KeyboardEntryActivity : public Activity {
 public:
  KeyboardEntryActivity(GfxRenderer& renderer, MappedInputManager& input, const std::string&, const std::string&,
                        size_t, InputType)
      : Activity("keyboard", renderer, input) {}
};
namespace HeaderBackTapTarget {
inline bool contains(int, int) { return false; }
}  // namespace HeaderBackTapTarget
class UITheme {
 public:
  struct Metrics {
    int topPadding = 0, headerHeight = 48;
  };
  static UITheme& getInstance() {
    static UITheme theme;
    return theme;
  }
  const Metrics& getMetrics() const {
    static Metrics metrics;
    return metrics;
  }
  void drawHeader(GfxRenderer&, const Rect&, const char*) {}
};
#define GUI UITheme::getInstance()
constexpr int UI_10_FONT_ID = 0;
enum { STR_APP_LOAD_FAILED, STR_LOADING };
inline const char* tr(int id) { return id == STR_LOADING ? "Loading" : "Load failed"; }

class HalFile {
 public:
  size_t fileSize() const { return 64; }
  int read(void* out, size_t size);
  void close() { host::record("file.close"); }
};
class StorageStub {
 public:
  bool openFileForRead(const char*, const std::string&, HalFile&);
};
extern StorageStub Storage;
constexpr unsigned MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
void* heap_caps_malloc(size_t size, unsigned flags);
void heap_caps_free(void* ptr);
size_t heap_caps_get_free_size(unsigned flags);

struct esp_elf {
  int (*entry)(int, char**) = nullptr;
};
using esp_elf_t = esp_elf;
int esp_elf_init(esp_elf_t* elf);
int esp_elf_relocate(esp_elf_t* elf, const uint8_t* image);
void esp_elf_deinit(esp_elf_t* elf);

namespace apps {
std::string appDir(const std::string& id);
std::string appFile(const std::string& id, const char* file);
struct AppInfo {
  const char* label() const { return "Fixture"; }
};
struct Registry {
  const AppInfo* find(const std::string&) const { return nullptr; }
};
inline Registry& registry() {
  static Registry value;
  return value;
}
class AuthInbox {
 public:
  AuthInbox();
  ~AuthInbox();
  AuthInbox(const AuthInbox&) = delete;
  AuthInbox& operator=(const AuthInbox&) = delete;
  static void* operator new(size_t size, const std::nothrow_t&) noexcept;
  static void operator delete(void* ptr) noexcept;
  int open(const char* state, char* redirect, size_t cap);
  int poll(int handle, char* code, size_t cap);
  void close(int handle);
  void shutdown();
  int id = 0;
  int active = 0;
};
}  // namespace apps
