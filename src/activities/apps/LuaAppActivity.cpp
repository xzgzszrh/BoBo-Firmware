#include "LuaAppActivity.h"

#include <ArduinoJson.h>
#include <BoboLua.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/task.h>
#include <multi_heap.h>

#include <cstring>
#include <ctime>
#include <new>
#include <utility>

#include "HapticFeedback.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "activities/MainTab.h"
#include "apps/AppGrants.h"
#include "apps/AppRegistry.h"
#include "apps/lua/LuaGfxCanvas.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "debug/DevProtocol.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"
#include "util/MemoryReclaim.h"
#include "util/PsramJson.h"
#include <bobo/os.h>
#include <bobo/mem.h>
#include <bobo/time.h>
LuaAppActivity* LuaAppActivity::current_ = nullptr;

namespace apps::lua {
namespace {

constexpr uint32_t kStackBytes = 48 * 1024;  // PSRAM: deep parser nesting never reaches internal RAM
constexpr size_t kArenaBytes = 1024 * 1024 + 192 * 1024;  // 1 MiB VM cap + allocator overhead
constexpr size_t kManifestCap = 8 * 1024;
constexpr uint32_t kExitGraceMs = 3000;
constexpr uint32_t kLongPressMs = 500;
constexpr uint32_t kForceExitHoldMs = 1500;
constexpr int kFastPerHalf = 30;  // host ghost cleanup: a HALF refresh after this many FAST ones
constexpr uint32_t kCommitWaitMs = 8000;

// The one task light apps run on: created on the first launch and kept (its
// stack in PSRAM, its control block on the heap), so no task is ever deleted
// while it might still be running a script.
struct HostTask {
  bobo::os::TaskHandle handle = nullptr;
  bobo::os::QueueHandle queue = nullptr;
};
HostTask& hostTask() {
  static HostTask task;
  return task;
}

const char* localeName() {
  switch (I18N.getLanguage()) {
    case Language::ZH_CN:
      return "zh_CN";
    case Language::ZH_TW:
      return "zh_TW";
    default:
      return "en";
  }
}

// Account-scoped data folder name: the bound owner id, else "guest".
std::string ownerTag() {
  const std::string owner = bobocloud::status().ownerId;
  std::string tag;
  for (const char c : owner) {
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-') tag += c;
    if (tag.size() >= 40) break;
  }
  return tag.empty() ? "guest" : tag;
}

// The VM heap of one run. SiFli (2.5.5 LUA1): one PSRAM block when there is one, else up to four pieces - the heap
// owns them (app/apps/multi_heap_sifli.cpp), `block` stays null. ESP32: one PSRAM block with the heap registered over it.
multi_heap_handle_t createVmHeap(size_t bytes, void*& block) {
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  block = nullptr;
  return multi_heap_create_split(bytes);
#else
  block = bobo::mem::alloc(bytes, bobo::mem::Psram | bobo::mem::Byte);
  return block ? multi_heap_register(block, bytes) : nullptr;
#endif
}

void destroyVmHeap(multi_heap_handle_t heap, void* block) {
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  (void)block;
  if (heap) multi_heap_destroy_split(heap);
#else
  (void)heap;
  if (block) bobo::mem::free(block);
#endif
}

}  // namespace

// One run of a light app: the bobolua::System of the boards, its VM, canvas,
// event queue and arena. Owned by the activity until it leaves; a session
// still busy then (a script stuck inside one C library call) finishes on its
// own and frees itself.
class LuaSession final : public bobolua::System {
 public:
  enum class Result : uint8_t { Running, Exited, Failed };

  LuaSession(LuaAppActivity& activity, GfxRenderer& renderer, const MappedInputManager& input, const std::string& id,
             apps::LaunchContext launch)
      : inUse_(id),
        activity_(&activity),
        renderer_(renderer),
        input_(input),
        services_(id, std::move(launch)),
        canvas_(renderer, canvasConfig(input), &gateThunk, this),
        vm_(*this, canvas_) {}
  apps::AppServices& services() { return services_; }
  // API 8 (bobolua::System), on the light-app task; AppServices checks the permissions again.
  bool logicalKeys() const { return manifest_.api >= 8; }
  int buttonsClaim(uint32_t keys, uint32_t gestures, uint32_t& granted) override {
    // Bidirectional projection at the Lua boundary only. AppServices still borrows independent ELF
    // roles, not page aliases. One logical claim can lend *both* the front and side page sources.
    static_assert(uint32_t(bobolua::kClaimUp) == apps::kKeyUp && uint32_t(bobolua::kClaimDown) == apps::kKeyDown &&
                  uint32_t(bobolua::kClaimConfirm) == apps::kKeyConfirm);
    const auto& map = input_.logicalButtonMap();
    const auto sources = map.sources(keys & bobolua::kLogicalKeyMask, gestures & bobo::svc::AllGestures);
    const auto lent = services_.claim(sources | (keys & bobolua::kClaimNarrowBackEdge), gestures, input_);
    granted = map.logicalKeys(lent);
    return services_.permitted(apps::perms::kButtons) ? bobolua::kOk : bobolua::kDenied;
  }
  uint32_t buttonsAvailable() override {
    return input_.logicalButtonMap().logicalKeys(bobo::svc::ButtonService::LendableRoles);
  }
  uint32_t buttonsGestures(uint32_t key) override {
    if (key & ~bobolua::kLogicalKeyMask) return 0;
    return input_.logicalButtonMap().gesturesFor(key);
  }
  int bookSize(int32_t& bytes) override {
    const int32_t n = services_.bookSize();
    if (n < 0) return n;
    bytes = n;
    return bobolua::kOk;
  }
  int bookRead(uint32_t offset, char* buf, size_t len, size_t& got) override {
    const int n = services_.bookRead(offset, buf, len);
    if (n < 0) return n;
    got = static_cast<size_t>(n);
    return bobolua::kOk;
  }
  int bookPosition(const char* ref, int progress) override { return services_.bookPosition(ref, progress); }
  int readingBegin(const char* key, const char* title) override { return services_.readingBegin(key, title); }
  int readingPage() override { return services_.readingPage(); }
  int readingVisible(bool visible) override { return services_.readingVisible(visible); }
  int readingFinish() override { return services_.readingFinish(); }
  int homePut(const char* key, const char* title, const char* author, const char* ref, const char* cover,
              int progress) override {
    return services_.homePut(key, title, author, ref, cover, progress);
  }
  int homeRemove(const char* key) override { return services_.homeRemove(key); }
  int homeClear() override { return services_.homeClear(); }
  ~LuaSession() override {
    if (source_) bobo::mem::free(source_);
    destroyVmHeap(heap_, arena_);
    if (events_) bobo::os::queue_destroy(events_);
    if (commitDone_) bobo::os::sem_destroy(commitDone_);
  }

  // Main task: reads the package, reserves memory and queues the session.
  bool begin(const std::string& id, std::string& error, std::string& detail);
  void post(const bobolua::Event& e) {
    if (events_) bobo::os::queue_send(events_, &e, bobo::os::kNoWait);
  }
  // Main task, every loop: performs a requested panel refresh.
  void serviceCommit();
  void markRendered() { firstRender_.store(false); }
  void askExit() {
    exit_.store(true);
    post(bobolua::Event{});  // wake the task
  }
  // Another light app takes the screen: this one ends without drawing again
  // (a refresh it is waiting for is withdrawn, so the next app starts at once).
  void leaveScreen() {
    activity_.store(nullptr);
    if (commitMode_.exchange(-1) >= 0) bobo::os::sem_give(commitDone_);
    askExit();
  }
  bool done() const { return state_.load() != kRunning; }
  Result result() const { return result_; }
  bobolua::Vm::ErrorKind errorKind() const { return errorKind_; }
  const char* errorText() const { return errorText_; }
  // The activity leaves: frees the session now or when its task finishes.
  static void release(LuaSession* s);

  // --- bobolua::System (all on the light-app task) ---
  void* heapRealloc(void* ptr, size_t bytes) override {
    return ptr ? multi_heap_realloc(heap_, ptr, bytes) : multi_heap_malloc(heap_, bytes);
  }
  void heapFree(void* ptr) override { multi_heap_free(heap_, ptr); }
  void commit(const bobolua::Rect* rects, int count, bobolua::Refresh mode) override;
  void requestFullRefresh() override { fullPending_ = true; }
  uint32_t monotonicMs() override { return bobo::time::millis(); }
  bool utcSeconds(int64_t& out) override;
  int32_t tzOffsetSeconds() override;
  uint64_t entropy64() override {
    // esp_random() draws on the hardware RNG with the radio off too; mixed with
    // timers this seeds games offline (not for cryptography).
    const uint64_t hi = esp_random(), lo = esp_random();
    return ((hi << 32) | lo) ^ static_cast<uint64_t>(esp_timer_get_time()) ^ (static_cast<uint64_t>(bobo::time::millis()) << 17);
  }
  const char* locale() override { return locale_; }
  void log(const char* line) override {
    LOG_INF("LUA", "%s", line);
    devproto::appLog(manifest_.id.c_str(), line);
  }
  FileResult readFile(const char* name, char* buf, size_t cap, size_t& len) override;
  bool writeFile(const char* name, const char* data, size_t len) override;
  void requestExit() override { exit_.store(true); }
  bool exitRequested() override { return exit_.load(); }
  bool available(const char* service) override { return !strcmp(service, "haptic") || !strcmp(service, "input.text"); }
  // Light-app task: asks the main loop for the system keyboard (one at a time).
  int textInput(const char* title, const char* initial, int maxBytes) override {
    if (kbBusy_.load()) return bobolua::kBusy;
    kbTitle_ = title ? title : "";
    kbText_ = initial ? initial : "";
    kbMax_ = maxBytes;
    kbBusy_.store(true);
    kbRequested_.store(true);
    return bobolua::kOk;
  }
  // Main task: the pending keyboard request, if any.
  bool takeKeyboardRequest(std::string& title, std::string& text, int& max) {
    if (!kbRequested_.exchange(false)) return false;
    title = kbTitle_;
    text = kbText_;
    max = kbMax_;
    return true;
  }
  // Main task: the keyboard's answer, delivered as a Text event.
  void keyboardDone(const bool accepted, const std::string& text) {
    kbText_ = accepted ? text : std::string();
    bobolua::Event e;
    e.type = bobolua::Event::Type::Text;
    e.value = accepted ? 1 : 0;
    e.text = kbText_.c_str();
    post(e);
  }
  int haptic(int ms) override {
    haptic_feedback::touchAction(ms >= 60);
    return bobolua::kOk;
  }

 private:
  enum : int { kRunning = 0, kDone = 1, kOrphaned = 2 };
  enum class Frame : uint8_t { None, Drawing, Hidden };

  static LuaGfxCanvas::Config canvasConfig(const MappedInputManager& input) {
    LuaGfxCanvas::Config c;
    c.statusBarHeight = MainTabs::statusBarHeight;
    c.touch = input.hasTouch();
    // The API 7 screen.keys contract. API 8 discovery instead reads buttonsAvailable().
    c.keyMask = (1u << static_cast<int>(bobolua::Key::Up)) | (1u << static_cast<int>(bobolua::Key::Down));
    c.scalePercent = ui::kLargeScreen ? 125 : 100;
    return c;
  }
  static bool gateThunk(void* ctx) { return static_cast<LuaSession*>(ctx)->gate(); }
  bool gate();
  void endFrame() {
    frame_.reset();
    frameState_ = Frame::None;
  }
  static void taskMain(void*);
  void run();
  std::string path(const char* name) const { return dataDir_ + "/" + name; }

  AppInUse inUse_;  // stop() can outlive the activity
  std::atomic<LuaAppActivity*> activity_;
  GfxRenderer& renderer_;
  const MappedInputManager& input_;
  apps::AppServices services_;
  LuaGfxCanvas canvas_;
  bobolua::Vm vm_;
  bobolua::Manifest manifest_;
  const char* locale_ = "zh_CN";
  std::string dataDir_;
  char* source_ = nullptr;
  size_t sourceLen_ = 0;
  void* arena_ = nullptr;
  multi_heap_handle_t heap_ = nullptr;
  bobo::os::QueueHandle events_ = nullptr;
  bobo::os::SemaphoreHandle commitDone_ = nullptr;
  std::atomic<bool> exit_{false};
  std::atomic<bool> firstRender_{true};
  std::atomic<int> commitMode_{-1};  // -1 none, else HalDisplay::RefreshMode
  std::atomic<int> state_{kRunning};
  // System keyboard handoff: kbBusy_ from the request until its Text event ran.
  std::atomic<bool> kbRequested_{false};
  std::atomic<bool> kbBusy_{false};
  std::string kbTitle_, kbText_;
  int kbMax_ = 256;
  std::unique_ptr<RenderLock> frame_;  // light-app task only
  Frame frameState_ = Frame::None;
  bool fullPending_ = false;
  int fastSinceHalf_ = 0;
  Result result_ = Result::Running;
  bobolua::Vm::ErrorKind errorKind_ = bobolua::Vm::ErrorKind::None;
  char errorText_[192] = {};
};

bool LuaSession::begin(const std::string& id, std::string& error, std::string& detail) {
  // app.json again at launch (API7.md §1): runtime, permissions.
  std::string text;
  JsonDocument doc(psramJson());
  if (!bobo::storage::readFileToString("LUA", appFile(id, "app.json"), kManifestCap, text) || deserializeJson(doc, text) ||
      strcmp(doc["runtime"] | "", "lua") != 0) {
    error = tr(STR_LUA_ERR_SOURCE);
    detail = "app.json";
    return false;
  }
  manifest_.id = id;
  manifest_.api = doc["api"] | 7;
  // API 8: the declared permissions the user has not switched off (bits = bobolua::Permission).
  services_.begin();
  manifest_.permissions = services_.permissions();
  manifest_.bookPath = services_.launch().bookPath;
  manifest_.ref = services_.launch().ref;
  manifest_.fromHome = services_.launch().fromHome;
  // Free PSRAM the reader's caches may hold, then the source and the arena.
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // SiFli: the arena may be split into pieces (multi_heap_create_split), so the total counts and one piece of
  // 256 KiB is enough - asking for one 1.25 MB block made a fragmented heap drop every glyph cache and still
  // fail (v1945).
  MemoryReclaim::ensurePsram(renderer_, 256 * 1024, kArenaBytes + 512 * 1024, id.c_str());
#else
  MemoryReclaim::ensurePsram(renderer_, kArenaBytes + 64 * 1024, kArenaBytes + 512 * 1024, id.c_str());
#endif
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("LUA", appFile(id, "main.lua"), file)) {
    error = tr(STR_LUA_ERR_SOURCE);
    detail = "main.lua";
    return false;
  }
  sourceLen_ = file.fileSize();
  if (sourceLen_ == 0 || sourceLen_ > bobolua::kMaxSourceBytes) {
    file.close();
    error = tr(STR_LUA_ERR_SOURCE);
    detail = "main.lua: 1..65536 bytes";
    return false;
  }
  source_ = static_cast<char*>(bobo::mem::alloc(sourceLen_, bobo::mem::Psram | bobo::mem::Byte));
  size_t got = 0;
  while (source_ && got < sourceLen_) {
    const int n = file.read(source_ + got, sourceLen_ - got);
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  file.close();
  heap_ = createVmHeap(kArenaBytes, arena_);
  events_ = bobo::os::queue_create(16, sizeof(bobolua::Event));
  commitDone_ = bobo::os::sem_create_binary();
  if (!source_ || got != sourceLen_ || !heap_ || !events_ || !commitDone_) {
    LOG_ERR("LUA", "%s: no memory (source %u, heap %p)", id.c_str(), static_cast<unsigned>(got), static_cast<void*>(heap_));
    error = tr(STR_APP_LOAD_FAILED);
    return false;
  }
  locale_ = localeName();
  dataDir_ = appDir(id) + "/user/lua/" + ownerTag();
  HostTask& host = hostTask();
  if (!host.handle) {
    host.queue = bobo::os::queue_create(1, sizeof(LuaSession*));
    auto* stack = static_cast<bobo::os::StackWord*>(bobo::mem::alloc(kStackBytes, bobo::mem::Psram | bobo::mem::Byte));
    auto* tcb = static_cast<StaticTask_t*>(bobo::mem::alloc(sizeof(StaticTask_t), bobo::mem::Internal | bobo::mem::Byte));
    if (host.queue && stack && tcb)
      host.handle = xTaskCreateStaticPinnedToCore(taskMain, "lua_app", kStackBytes, nullptr, 1, stack, tcb, 1);
    if (!host.handle) {
      LOG_ERR("LUA", "light-app task could not start");
      error = tr(STR_APP_LOAD_FAILED);
      return false;
    }
  }
  LuaSession* self = this;
  if (!bobo::os::queue_send(host.queue, &self, bobo::os::kNoWait)) {  // the previous session is still finishing
    error = tr(STR_LUA_ERR_BUSY);
    return false;
  }
  LOG_INF("LUA", "%s: %u B source, perms 0x%x, data %s, PSRAM free %u", id.c_str(), static_cast<unsigned>(sourceLen_),
          static_cast<unsigned>(manifest_.permissions), dataDir_.c_str(),
          static_cast<unsigned>(bobo::mem::free_size(bobo::mem::Psram)));
  return true;
}

void LuaSession::taskMain(void*) {
  for (;;) {
    LuaSession* s = nullptr;
    if (bobo::os::queue_recv(hostTask().queue, &s, bobo::os::kForever) && s) s->run();
  }
}

void LuaSession::run() {
  vm_.start(manifest_, source_, sourceLen_);
  endFrame();
  bobo::mem::free(source_);
  source_ = nullptr;
  while (vm_.running() && !exit_.load()) {
    const int32_t wait = vm_.nextTimerMs();
    bobolua::Event ev;
    // No timer: sleep until input (askExit() posts a wake-up event too). A
    // chain of after(0) slices still gives the idle task a tick between slices.
    if (wait == 0) bobo::os::sleep_ticks(1);
    const bobo::os::Ticks ticks = wait < 0 ? bobo::os::kForever : bobo::os::ms(wait);
    if (bobo::os::queue_recv(events_, &ev, ticks) && !exit_.load()) {
      vm_.dispatch(ev);
      if (ev.type == bobolua::Event::Type::Text) kbBusy_.store(false);
    }
    if (vm_.running() && !exit_.load()) vm_.runTimers();
    endFrame();
  }
  const bool hostExit = vm_.running();
  if (hostExit) vm_.stop();  // leaving or sleeping: stop() gets its chance to save
  endFrame();
  const bobolua::Stats st = vm_.stats();
  errorKind_ = vm_.errorKind();
  snprintf(errorText_, sizeof(errorText_), "%s", vm_.error());
  result_ = errorKind_ != bobolua::Vm::ErrorKind::None ? Result::Failed : Result::Exited;
  LOG_INF("LUA", "%s: ended (%s), %u callbacks, max %u instr / %u ms, heap peak %u B", manifest_.id.c_str(),
          result_ == Result::Failed ? errorText_ : hostExit ? "host exit" : "app exit", st.callbacks,
          st.maxInstructions, st.maxMs, static_cast<unsigned>(st.heapPeak));
  multi_heap_handle_t heap = heap_;
  void* block = arena_;
  heap_ = nullptr;
  arena_ = nullptr;
  destroyVmHeap(heap, block);
  if (state_.exchange(kDone) == kOrphaned) delete this;
}

void LuaSession::release(LuaSession* s) {
  if (!s) return;
  s->activity_.store(nullptr);
  if (s->commitMode_.exchange(-1) >= 0) bobo::os::sem_give(s->commitDone_);
  if (s->state_.exchange(kOrphaned) == kDone) delete s;
}

// The framebuffer is the app's only while its screen was the last one drawn
// (as for ELF apps): over the control center its drawing would land on theirs.
bool LuaSession::gate() {
  if (frameState_ != Frame::None) return frameState_ == Frame::Drawing;
  LuaAppActivity* activity = activity_.load();
  if (activity) {
    frame_.reset(new (std::nothrow) RenderLock());
    if (frame_ && (firstRender_.load() || activityManager.retainsFrameFor(activity))) {
      frameState_ = Frame::Drawing;
      return true;
    }
  }
  frame_.reset();
  frameState_ = Frame::Hidden;
  return false;
}

// Light-app task: hands the refresh to the main loop (hardware stays on the
// main task) and waits until it is on the glass.
void LuaSession::commit(const bobolua::Rect*, int, const bobolua::Refresh mode) {
  if (frameState_ != Frame::Drawing || !activity_.load()) {
    endFrame();
    return;
  }
  bool half = mode == bobolua::Refresh::Half || fullPending_ || ++fastSinceHalf_ >= kFastPerHalf;
  if (half) {
    fullPending_ = false;
    fastSinceHalf_ = 0;
  }
  endFrame();
  commitMode_.store(half ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  if (bobo::os::sem_take(commitDone_, bobo::os::ms(kCommitWaitMs))) return;
  // Covered for a long time (another screen owns the main loop): withdraw the
  // request, or wait for the give the main loop is making right now, so no
  // stale give lets the next commit return before its refresh.
  if (commitMode_.exchange(-1) < 0) bobo::os::sem_take(commitDone_, bobo::os::ms(1000));
}

void LuaSession::serviceCommit() {
  const int mode = commitMode_.load();
  if (mode < 0) return;
  {
    RenderLock lock;
    LuaAppActivity* activity = activity_.load();
    if (activity && (firstRender_.load() || activityManager.retainsFrameFor(activity)))
      renderer_.displayBuffer(static_cast<HalDisplay::RefreshMode>(mode));
  }
  if (commitMode_.exchange(-1) >= 0) bobo::os::sem_give(commitDone_);
}

bool LuaSession::utcSeconds(int64_t& out) {
  // Before 2025-01-01 means the clock was never set (bobo_time, API 5).
  const time_t now = time(nullptr);
  if (now < 1735689600) return false;
  out = static_cast<int64_t>(now);
  return true;
}

int32_t LuaSession::tzOffsetSeconds() {
  const time_t now = time(nullptr);
  struct tm local {};
  struct tm utc {};
  localtime_r(&now, &local);
  gmtime_r(&now, &utc);
  int days = local.tm_yday - utc.tm_yday;
  if (local.tm_year != utc.tm_year) days = local.tm_year > utc.tm_year ? 1 : -1;
  return ((days * 24 + local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min) * 60 + local.tm_sec - utc.tm_sec;
}

bobolua::System::FileResult LuaSession::readFile(const char* name, char* buf, const size_t cap, size_t& len) {
  const std::string p = path(name);
  if (!bobo::storage::exists(p.c_str())) return FileResult::Missing;
  bobo::storage::File file = bobo::storage::open(p.c_str(), O_RDONLY);
  if (!file) return FileResult::Error;
  const size_t size = file.fileSize();
  if (size > cap) {
    file.close();
    return FileResult::Error;
  }
  len = 0;
  while (len < size) {
    const int n = file.read(buf + len, size - len);
    if (n <= 0) break;
    len += static_cast<size_t>(n);
  }
  file.close();
  return len == size ? FileResult::Ok : FileResult::Error;
}

bool LuaSession::writeFile(const char* name, const char* data, const size_t len) {
  const std::string p = path(name), tmp = p + ".tmp";
  if (!bobo::storage::ensureDirectoryExists(dataDir_.c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("LUA", tmp, file)) return false;
  const bool wrote = file.write(data, len) == len;
  const bool closed = file.close();
  return wrote && closed && bobo::storage::replaceFile(tmp.c_str(), p.c_str());
}

}  // namespace apps::lua

using apps::lua::LuaSession;
using apps::lua::kExitGraceMs;
using apps::lua::kForceExitHoldMs;
using apps::lua::kLongPressMs;

LuaAppActivity::LuaAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId,
                               apps::LaunchContext launch)
    : Activity("LuaApp", renderer, mappedInput), appId_(std::move(appId)), launch_(std::move(launch)) {}

void LuaAppActivity::buttonClaim(uint32_t& owner, uint16_t& keys, uint8_t& gestures) const {
  owner = 0;
  keys = 0;
  gestures = 0;
  if (session_ && !session_->done()) session_->services().buttonClaim(owner, keys, gestures);
}

bool LuaAppActivity::isReadingTextVisible() const {
  return session_ && !session_->done() && session_->services().readingTextVisible() &&
         activityManager.retainsFrameFor(this);
}

// API 8: gestures of the keys the app borrowed, as {type="key", key=, gesture=, claimed=true}.
void LuaAppActivity::postClaimedKeys() {
  apps::AppServices::KeyEvent keys[8];
  const int n = session_->services().pollKeys(mappedInput, bobo::time::millis(), keys, 8);
  for (int i = 0; i < n; ++i) {
    bobolua::Event e;
    e.type = bobolua::Event::Type::Key;
    e.claimedKey = mappedInput.logicalButtonMap().logicalKeys(keys[i].key);
    if (!e.claimedKey) continue;  // never send raw roles or ELF page aliases into the Lua VM
    e.gesture = keys[i].gesture;
    e.longPress = keys[i].gesture == 2;
    session_->post(e);
  }
}

LuaAppActivity::~LuaAppActivity() {
  LuaSession::release(session_);
  session_ = nullptr;
}

bool LuaAppActivity::appRunning() const { return session_ && !session_->done(); }

void LuaAppActivity::requestExit() {
  if (session_) session_->askExit();
}

void LuaAppActivity::onEnter() {
  Activity::onEnter();
  // One light app at a time: the task runs sessions in turn, so an app started
  // over another one (dev app.run, a launch from a system sheet) would wait
  // behind it forever. The one underneath ends now (stop() runs off screen) and
  // its screen closes as soon as it is in front again.
  if (current_ && current_ != this && current_->session_) current_->session_->leaveScreen();
  current_ = this;
  session_ = new (std::nothrow) LuaSession(*this, renderer, mappedInput, appId_, launch_);
  if (!session_) {
    error_ = tr(STR_APP_LOAD_FAILED);
  } else if (!session_->begin(appId_, error_, detail_)) {
    delete session_;  // never queued: no task holds it
    session_ = nullptr;
  }
  requestUpdate();
}

void LuaAppActivity::onExit() {
  if (session_ && !session_->done()) {
    // Leaving (home, sleep, another app): the script's budget hook sees the
    // request within a few thousand instructions and stop() runs.
    session_->askExit();
    for (uint32_t waited = 0; !session_->done() && waited < kExitGraceMs; waited += 20) {
      session_->serviceCommit();
      bobo::os::sleep_ms(20);
    }
    if (!session_->done()) LOG_ERR("LUA", "%s: still busy after %u ms; it ends on its own", appId_.c_str(), kExitGraceMs);
  }
  if (session_) session_->services().end();  // reading time stops, home books written, keys back
  LuaSession::release(session_);
  session_ = nullptr;
  if (current_ == this) current_ = nullptr;
  Activity::onExit();
}

void LuaAppActivity::pollKey(const int button, const uint8_t key) {
  using B = MappedInputManager::Button;
  const B b = static_cast<B>(button);
  const int i = key == static_cast<uint8_t>(bobolua::Key::Up) ? 0 : 1;
  const uint32_t now = bobo::time::millis();
  bobolua::Event e;
  e.type = bobolua::Event::Type::Key;
  e.key = static_cast<bobolua::Key>(key);
  const bool pressed = mappedInput.isPressed(b);
  if (pressed && !keyDownSince_[i]) {
    keyDownSince_[i] = now ? now : 1;
    keyLongSent_[i] = false;
  }
  if (pressed && !keyLongSent_[i] && now - keyDownSince_[i] >= kLongPressMs) {
    e.longPress = true;
    session_->post(e);
    keyLongSent_[i] = true;
  }
  if (mappedInput.wasReleased(b) || (!pressed && keyDownSince_[i])) {
    if (!keyLongSent_[i]) session_->post(e);
    keyDownSince_[i] = 0;
    keyLongSent_[i] = false;
  }
}

void LuaAppActivity::postInput() {
  using B = MappedInputManager::Button;
  // A borrowed key arrives only as its claimed event; the others as before.
  postClaimedKeys();
  apps::AppServices& services = session_->services();
  const bool logical = session_->logicalKeys();
  const auto& map = mappedInput.logicalButtonMap();
  if ((!logical || map.logicalKeys(apps::kKeyUp)) && !services.claimsLegacy(mappedInput, static_cast<int>(B::Up)))
    pollKey(static_cast<int>(B::Up), static_cast<uint8_t>(bobolua::Key::Up));
  else keyDownSince_[0] = 0, keyLongSent_[0] = false;
  if ((!logical || map.logicalKeys(apps::kKeyDown)) && !services.claimsLegacy(mappedInput, static_cast<int>(B::Down)))
    pollKey(static_cast<int>(B::Down), static_cast<uint8_t>(bobolua::Key::Down));
  else keyDownSince_[1] = 0, keyLongSent_[1] = false;
  for (const auto& [button, key] : {std::pair{B::Left, bobolua::Key::Left}, std::pair{B::Right, bobolua::Key::Right}}) {
    if (services.claimsLegacy(mappedInput, static_cast<int>(button)) || !mappedInput.wasReleased(button)) continue;
    bobolua::Event e;
    e.type = bobolua::Event::Type::Key;
    e.key = key;
    if (logical) {
      const auto dest = map.logicalKeys(button == B::Left ? apps::kKeyLeft : apps::kKeyRight);
      if (!dest) continue;
      e.key = dest == bobolua::kClaimUp ? bobolua::Key::Up : bobolua::Key::Down;
    }
    session_->post(e);
  }
  int x = 0, y = 0;
  bobolua::Event e;
  if (mappedInput.wasScreenLongPress(x, y)) {
    e.type = bobolua::Event::Type::LongTap;
    e.x = x, e.y = y;
    session_->post(e);
    haptic_feedback::touchAction(true);
  } else if (mappedInput.wasScreenTapped(x, y) && !HeaderBackTapTarget::contains(x, y)) {
    e.type = bobolua::Event::Type::Tap;
    e.x = x, e.y = y;
    session_->post(e);
    haptic_feedback::touchAction(false);
  }
  int sx = 0, sy = 0;
  const auto dir = mappedInput.wasSwipe(sx, sy);
  if (dir != MappedInputManager::SwipeDir::None) {
    bobolua::Event s;
    s.type = bobolua::Event::Type::Swipe;
    s.x = sx, s.y = sy;
    s.dx = dir == MappedInputManager::SwipeDir::Left ? -1 : dir == MappedInputManager::SwipeDir::Right ? 1 : 0;
    s.dy = dir == MappedInputManager::SwipeDir::Up ? -1 : dir == MappedInputManager::SwipeDir::Down ? 1 : 0;
    session_->post(s);
  }
}

void LuaAppActivity::loop() {
  if (!session_) {  // error page
    int x = 0, y = 0;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y))
      finish();
    return;
  }
  session_->serviceCommit();
  session_->services().drain();  // API 8: home books, positions, reading sessions the app queued
  if (session_->done()) {
    if (session_->result() == LuaSession::Result::Failed) {
      using K = bobolua::Vm::ErrorKind;
      switch (session_->errorKind()) {
        case K::Budget:
          error_ = tr(STR_LUA_ERR_BUDGET);
          break;
        case K::Memory:
          error_ = tr(STR_LUA_ERR_MEMORY);
          break;
        case K::Load:
        case K::Source:
          error_ = tr(STR_LUA_ERR_LOAD);
          break;
        default:
          error_ = tr(STR_LUA_ERR_RUNTIME);
      }
      detail_ = session_->errorText();
      session_->services().end();
      LuaSession::release(session_);
      session_ = nullptr;
      requestUpdate();
    } else {
      finish();
    }
    return;
  }
  // The system's way out stays: Back (or a long Back press) closes the app.
  if (mappedInput.isPressed(MappedInputManager::Button::Back)) {
    if (!backHeldSince_) backHeldSince_ = bobo::time::millis();
    if (bobo::time::millis() - backHeldSince_ > kForceExitHoldMs) session_->askExit();
  } else {
    backHeldSince_ = 0;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture()) {
    session_->askExit();
    return;
  }
  // bobo.input.text: the system keyboard over the app; the answer goes back as an event.
  std::string kbTitle, kbText;
  int kbMax = 256;
  if (session_->takeKeyboardRequest(kbTitle, kbText, kbMax)) {
    auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, kbTitle, kbText,
                                                             static_cast<size_t>(kbMax), InputType::Text);
    if (!keyboard) {
      session_->keyboardDone(false, std::string());
      return;
    }
    startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
      if (!session_) return;
      session_->keyboardDone(!result.isCancelled,
                             result.isCancelled ? std::string() : std::get<KeyboardResult>(result.data).text);
    });
    return;
  }
  // Another screen took the panel (control center, AI sheet): suspend.
  if (visible_ && firstRenderDone_ && !activityManager.retainsFrameFor(this)) {
    visible_ = false;
    session_->post(bobolua::Event{bobolua::Event::Type::Suspend});
  }
  postInput();
}

void LuaAppActivity::render(RenderLock&&) {
  if (session_) {
    if (!firstRenderDone_) {
      firstRenderDone_ = true;
      session_->markRendered();
      return;  // the app paints its first screen itself
    }
    // Back in front after another screen: the app repaints everything.
    visible_ = true;
    session_->post(bobolua::Event{bobolua::Event::Type::Resume});
    session_->post(bobolua::Event{bobolua::Event::Type::Redraw});
    return;
  }
  // Error page (placeholder layout: the system header and centered text).
  const auto* info = apps::registry().find(appId_);
  const auto& m = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, renderer.getScreenWidth(), m.headerHeight},
                 info ? info->label() : appId_.c_str());
  const int mid = renderer.getScreenHeight() / 2;
  renderer.drawCenteredText(UI_10_FONT_ID, mid - renderer.getLineHeight(UI_10_FONT_ID),
                            error_.empty() ? tr(STR_LOADING) : error_.c_str());
  if (!detail_.empty()) {
    const int side = m.contentSidePadding;
    int y = mid + renderer.getLineHeight(SMALL_FONT_ID);
    for (const auto& line :
         renderer.wrappedText(SMALL_FONT_ID, detail_.c_str(), renderer.getScreenWidth() - 2 * side, 4)) {
      renderer.drawText(SMALL_FONT_ID, side, y, line.c_str());
      y += renderer.getLineHeight(SMALL_FONT_ID);
    }
  }
  if (!error_.empty())
    renderer.drawCenteredText(SMALL_FONT_ID, renderer.getScreenHeight() - renderer.getLineHeight(SMALL_FONT_ID) * 4,
                              tr(STR_LUA_ERR_HINT));
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
