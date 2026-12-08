#include "ElfAppActivity.h"

#include <CryptoPsa.h>
#include <bobo/storage.h>
#include <HalSystem.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/appabi.h>
// LDF anchor, never compiled: PlatformIO's library finder reads #include lines as text (also inside #if 0) and
// finds lib/elf_loader through these two, as before bobo::appabi, so its link position stays the same. The code
// loads apps through <bobo/appabi.h> (ESP32: lib/elf_loader behind always-inline forwarders).
#if 0
#include <elf_loader_config.h>
#include <esp_elf.h>
#endif
#include <bobo/mem.h>

#include <algorithm>
#include <cstring>

#include "../../../app-sdk/include/bobo_app.h"
#include "HapticFeedback.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/AppAuthInbox.h"
#include "apps/AppRegistry.h"
#include "apps/ElfHost.h"
#include "apps/OfficialMusic.h"
#include "apps/lua/LightAppGestures.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/MemoryReclaim.h"
#include <bobo/os.h>
#include <bobo/time.h>
ElfAppActivity* ElfAppActivity::current_ = nullptr;
ElfAppActivity::ExitInfo ElfAppActivity::lastExit_;

namespace {
constexpr size_t kMaxElfBytes = 512 * 1024;
constexpr uint32_t kTaskStack = 12 * 1024;
constexpr uint8_t kTaskPriority = 1;
constexpr uint32_t kExitGraceMs = 3000;
constexpr uint32_t kForceExitHoldMs = 1500;
constexpr size_t kKeyboardMax = 1024;
constexpr uint32_t kReclaimWaitMs = 5000;
// PSRAM an app should find free when it starts: its working buffers come from
// there (米家: a 256 KB HTTP response buffer plus ~160 KB of request buffers).
constexpr size_t kAppPsramLargest = 512 * 1024;
constexpr size_t kAppPsramFree = 1024 * 1024;

// bobo_app.h event and button codes.
enum : int { EV_BUTTON = 1, EV_TAP = 2, EV_LONG_TAP = 3, EV_SWIPE = 4, EV_REDRAW = 5, EV_EXIT = 6 };

// The ELF checks (this CPU, float ABI, header bounds) are bobo::appabi::check(): they differ per chip.

// Where the loader put the app, for crash reports: the code's run address and
// each data block, with their addresses in app.elf.
void describeLoad(const bobo::appabi::Module& elf, const uint8_t* image, HalSystem::AppRecord& record) {
  bobo::appabi::regions(elf, image, [&record](const uint32_t link, const uint32_t addr, const uint32_t size) {
    if (size == 0 || record.regionCount >= HalSystem::AppRecord::kMaxRegions) return;
    record.regions[record.regionCount++] = {link, addr, size};
  });
}
}  // namespace

ElfAppActivity::ElfAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId,
                               apps::LaunchContext launch)
    : Activity("ElfApp", renderer, mappedInput), appId_(appId), services_(std::move(appId), std::move(launch)) {}

bool ElfAppActivity::isReadingTextVisible() const {
  return running_.load() && services_.readingTextVisible() && activityManager.retainsFrameFor(this);
}

float ElfAppActivity::backEdgeFraction() const {
  return services_.narrowBackEdge() ? lightapp::kBackEdgeFrac : Activity::backEdgeFraction();
}

// API 8: gestures of the keys the app borrowed (bobo_buttons_claim) as BOBO_EV_KEY.
void ElfAppActivity::postClaimedKeys() {
  apps::AppServices::KeyEvent keys[8];
  const int n = services_.pollKeys(mappedInput, bobo::time::millis(), keys, 8);
  for (int i = 0; i < n; ++i) {
    int code = 0;
    switch (keys[i].key) {
      case apps::kKeyUp:
        code = BOBO_BTN_UP;
        break;
      case apps::kKeyDown:
        code = BOBO_BTN_DOWN;
        break;
      case apps::kKeyLeft:
        code = BOBO_BTN_LEFT;
        break;
      case apps::kKeyRight:
        code = BOBO_BTN_RIGHT;
        break;
      case apps::kKeyConfirm:
        code = BOBO_BTN_CONFIRM;
        break;
      case apps::kKeyPageBack:
        code = BOBO_BTN_PAGE_BACK;
        break;
      case apps::kKeyPageForward:
        code = BOBO_BTN_PAGE_FORWARD;
        break;
      default:
        continue;
    }
    post({BOBO_EV_KEY, code, keys[i].gesture, 0, 0, 0});
  }
}

ElfAppActivity::~ElfAppActivity() { unload(); }

bool ElfAppActivity::load() {
  // The reader's font and caches can hold most of PSRAM; make room first.
  MemoryReclaim::ensurePsram(renderer, kAppPsramLargest, kAppPsramFree, appId_.c_str());
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("APPS", apps::appFile(appId_, "app.elf"), file)) {
    error_ = tr(STR_APP_LOAD_FAILED);
    return false;
  }
  const size_t size = file.fileSize();
  if (size < 64 || size > kMaxElfBytes) {
    LOG_ERR("APPS", "%s: app.elf size %u not accepted", appId_.c_str(), static_cast<unsigned>(size));
    error_ = tr(STR_APP_LOAD_FAILED);
    return false;
  }
  // The file image is only needed while relocating; the loader copies the
  // sections into their own PSRAM blocks.
  auto* image = static_cast<uint8_t*>(bobo::mem::alloc(size, bobo::mem::Psram | bobo::mem::Byte));
  if (!image) {
    error_ = tr(STR_APP_LOAD_FAILED);
    return false;
  }
  size_t got = 0;
  while (got < size) {
    const int n = file.read(image + got, size - got);
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  file.close();
  char why[120] = "short read";
  const bobo::appabi::Verdict verdict = got == size ? bobo::appabi::check(image, size, why, sizeof(why)) : bobo::appabi::Verdict::Damaged;
  if (verdict != bobo::appabi::Verdict::Ok) {
    LOG_ERR("APPS", "%s: app.elf refused before relocation: %s", appId_.c_str(), why);
    bobo::mem::free(image);
    error_ = verdict == bobo::appabi::Verdict::OtherDevice ? tr(STR_APP_UNSUPPORTED_DEVICE) : tr(STR_APP_LOAD_FAILED);
    return false;
  }
  HalSystem::AppRecord record{};
  musicPickerOffered_ = crypto::sha256(image, size, record.sha256) &&
                       apps::officialmusic::matchesImage(appId_, record.sha256);
  elf_.reset(new (std::nothrow) bobo::appabi::Module{});
  int ret = -1;
  if (elf_ && bobo::appabi::init(elf_.get()) == 0) ret = bobo::appabi::relocate(elf_.get(), image);
  if (ret == 0) describeLoad(*elf_, image, record);
  bobo::mem::free(image);
  if (ret != 0) {
    LOG_ERR("APPS", "%s: relocation failed (%d); a missing host symbol is logged above", appId_.c_str(), ret);
    if (elf_) bobo::appabi::deinit(elf_.get());
    elf_.reset();
    error_ = tr(STR_APP_LOAD_FAILED);
    return false;
  }
  loaded_ = true;
  // Survives a panic reset: the crash report names this app and maps its addresses.
  snprintf(record.id, sizeof(record.id), "%s", appId_.c_str());
  if (const auto* info = apps::registry().find(appId_))
    snprintf(record.version, sizeof(record.version), "%s", info->version.c_str());
  record.startedMs = bobo::time::millis();
  HalSystem::setApp(record);
  LOG_INF("APPS", "%s: loaded %u bytes, code at 0x%08x (app.elf 0x%x), sha256 %02x%02x%02x%02x, PSRAM free %u",
          appId_.c_str(), static_cast<unsigned>(size), static_cast<unsigned>(record.regions[0].addr),
          static_cast<unsigned>(record.regions[0].link), record.sha256[0], record.sha256[1], record.sha256[2],
          record.sha256[3], static_cast<unsigned>(bobo::mem::free_size(bobo::mem::Psram)));
  return true;
}

void ElfAppActivity::unload() {
  if (!loaded_) return;
  bobo::appabi::deinit(elf_.get());
  elf_.reset();
  loaded_ = false;
}

void ElfAppActivity::releaseHostResources() {
  apps::elfhost::audioClose();
  apps::elfhost::sdCloseAll();
  apps::elfhost::imageForgetPanel();
  apps::elfhost::netClose();
  keepAwake_ = false;
}

void ElfAppActivity::taskMain(void* arg) {
  auto* self = static_cast<ElfAppActivity*>(arg);
  std::string dir = apps::appDir(self->appId_);
  apps::officialmusic::LaunchArgs args(self->appId_.data(), dir.data(), self->musicPickerOffered_);
  // API 8: opened with a book (reading engine) or from its home entry: argv[2] = the book ("" for
  // a home entry), argv[3] = the app's stored ref.
  const apps::LaunchContext& launch = self->services_.launch();
  std::string book = launch.bookPath, ref = launch.ref;
  char* launchArgv[5] = {self->appId_.data(), dir.data(), book.data(), ref.data(), nullptr};
  const bool withLaunch = launch.any() && !self->musicPickerOffered_;
  HalSystem::setAppRunning(true);
  const int rc = withLaunch ? bobo::appabi::entry(*self->elf_)(4, launchArgv)
                            : bobo::appabi::entry(*self->elf_)(args.argc, args.argv);
  HalSystem::setAppRunning(false);
  self->endFrame();
  self->authInbox_.reset();
  self->releaseHostResources();
  self->exitCode_ = rc;
  self->stackLeft_ = static_cast<uint32_t>(bobo::os::stack_low_water(nullptr));
  LOG_INF("APPS", "%s: app_main returned %d, stack left %u", self->appId_.c_str(), rc,
          static_cast<unsigned>(self->stackLeft_));
  self->running_ = false;
  bobo::os::task_exit();
}

void ElfAppActivity::onEnter() {
  Activity::onEnter();
  current_ = this;
  events_ = bobo::os::queue_create(16, sizeof(Event));
  keyboardDone_ = bobo::os::sem_create_binary();
  reclaimDone_ = bobo::os::sem_create_binary();
  services_.begin();  // API 8: permissions; a book opened as engine goes into 最近阅读
  if (events_ && keyboardDone_ && reclaimDone_ && load()) {
    running_ = true;
    if (!bobo::os::spawn({"elf_app", kTaskStack, kTaskPriority, bobo::os::Core::App}, taskMain, this, &task_)) {
      running_ = false;
      task_ = nullptr;
      error_ = tr(STR_APP_LOAD_FAILED);
    }
  }
  // The error page; for a running app (which draws itself) this render marks
  // the framebuffer as the app's (see beginFrame()).
  requestUpdate();
}

void ElfAppActivity::onExit() {
  if (running_) {
    // Leaving without the app's consent (home gesture, sleep): ask it to
    // stop, then reclaim it.
    exitRequested_ = true;
    post({EV_EXIT, 0, 0, 0, 0, 0});
    if (keyboardOpen_) bobo::os::sem_give(keyboardDone_);
    if (reclaimRequested_.exchange(false)) bobo::os::sem_give(reclaimDone_);
    for (uint32_t waited = 0; running_ && waited < kExitGraceMs; waited += 20) bobo::os::sleep_ms(20);
    if (running_) {
      LOG_ERR("APPS", "%s: did not exit, stopping its task", appId_.c_str());
      if (!frame_) {
        bobo::os::task_delete(task_);
        running_ = false;
        HalSystem::setAppRunning(false);
        recordExit(true);
      }
    } else {
      recordExit(false);
    }
  }
  task_ = nullptr;
  services_.end();  // reading time stops, home books and positions are written, keys go back
  // A task that still runs (holding the display) keeps its code alive.
  if (!running_) {
    authInbox_.reset();
    releaseHostResources();
    unload();
  }
  if (events_) bobo::os::queue_destroy(events_);
  if (keyboardDone_) bobo::os::sem_destroy(keyboardDone_);
  if (reclaimDone_) bobo::os::sem_destroy(reclaimDone_);
  events_ = nullptr;
  keyboardDone_ = nullptr;
  reclaimDone_ = nullptr;
  current_ = nullptr;
  Activity::onExit();
}

void ElfAppActivity::requestExit() {
  if (!running_ || exitRequested_) return;
  exitRequested_ = true;
  post({EV_EXIT, 0, 0, 0, 0, 0});
}

void ElfAppActivity::recordExit(const bool forced) {
  if (exitRecorded_) return;
  exitRecorded_ = true;
  lastExit_.id = appId_;
  lastExit_.code = forced ? -1 : exitCode_;
  lastExit_.stackLeft = forced ? 0 : stackLeft_;
  lastExit_.forced = forced;
  ++lastExit_.count;
}

void ElfAppActivity::post(const Event& ev) {
  if (events_ && bobo::os::queue_send(events_, &ev, bobo::os::kNoWait) && (ev.type == EV_TAP || ev.type == EV_LONG_TAP)) {
    haptic_feedback::touchAction(ev.type == EV_LONG_TAP);
  }
}

void ElfAppActivity::postEvent(const int type, const int button) { post({type, button, 0, 0, 0, 0}); }

bool ElfAppActivity::waitEvent(Event& ev, const uint32_t timeoutMs) {
  endFrame();  // never wait for input while holding the display
  if (exitRequested_) {
    ev = {EV_EXIT, 0, 0, 0, 0, 0};
    return true;
  }
  return bobo::os::queue_recv(events_, &ev, bobo::os::ms(timeoutMs));
}

bool ElfAppActivity::keyboard(const char* title, const char* initial, std::string& out, const bool password) {
  endFrame();
  if (exitRequested_) return false;
  kbTitle_ = title ? title : "";
  kbText_ = initial ? initial : "";
  kbPassword_ = password;
  kbAccepted_ = false;
  keyboardRequested_ = true;
  bobo::os::sem_take(keyboardDone_, bobo::os::kForever);
  if (!kbAccepted_) return false;
  out = kbText_;
  return true;
}

bool ElfAppActivity::reclaimPsram(const size_t largestBlock, const size_t totalFree) {
  endFrame();  // ensurePsram takes the display lock on the main task
  if (exitRequested_) return false;
  reclaimLargest_ = largestBlock;
  reclaimTotal_ = totalFree;
  reclaimOk_ = false;
  reclaimRequested_ = true;
  if (!bobo::os::sem_take(reclaimDone_, bobo::os::ms(kReclaimWaitMs))) {
    reclaimRequested_ = false;
    return false;
  }
  return reclaimOk_;
}

bool ElfAppActivity::beginFrame() {
  if (frameState_ != Frame::None) return frameState_ == Frame::Drawing;
  frame_.reset(new (std::nothrow) RenderLock());
  // The framebuffer is ours only while this screen was the last one drawn:
  // over the control center or the AI sheet the app's drawing would land on
  // theirs. The app repaints on the REDRAW render() posts when it is back.
  if (firstRender_.load() || activityManager.retainsFrameFor(this)) {
    frameState_ = Frame::Drawing;
    return true;
  }
  frame_.reset();
  frameState_ = Frame::Hidden;
  return false;
}

void ElfAppActivity::endFrame() {
  frame_.reset();
  frameState_ = Frame::None;
}

int ElfAppActivity::authInboxOpen(const char* expectedState, char* redirectUri, const size_t cap) {
  endFrame();
  if (redirectUri && cap) redirectUri[0] = '\0';
  if (exitRequested_) return BOBO_AUTH_ERR_INVALID;
  if (!authInbox_) authInbox_ = makeUniqueNoThrow<apps::AuthInbox>();
  if (!authInbox_) {
    LOG_ERR("APPS", "OAuth inbox allocation failed");
    return BOBO_AUTH_ERR_INTERNAL;
  }
  return authInbox_->open(expectedState, redirectUri, cap);
}

int ElfAppActivity::authInboxPoll(const int handle, char* code, const size_t cap) {
  endFrame();
  if (code && cap) code[0] = '\0';
  if (exitRequested_) {
    if (authInbox_) authInbox_->shutdown();
    return BOBO_AUTH_ERR_INVALID;
  }
  return authInbox_ ? authInbox_->poll(handle, code, cap) : BOBO_AUTH_ERR_INVALID;
}

void ElfAppActivity::authInboxClose(const int handle) {
  endFrame();
  if (authInbox_) authInbox_->close(handle);
}

void ElfAppActivity::loop() {
  if (task_ && !running_) {  // app_main returned
    recordExit(false);
    task_ = nullptr;
    if (musicPickerOffered_ && !exitRequested_ && exitCode_ == MUSIC_OPEN_PICKER) {
      musicPickerOffered_ = false;
      unload();  // The picker and decoder own no app pointers or file handles.
      auto picker = apps::officialmusic::makePicker(renderer, mappedInput);
      if (picker) {
        startActivityForResult(std::move(picker), [](const ActivityResult&) { finish(); });
        return;
      }
    }
    finish();
    return;
  }
  if (!running_) {  // load error page
    int x = 0, y = 0;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y))
      finish();
    return;
  }
  services_.drain();  // API 8: home books, positions, reading sessions the app queued
  if (reclaimRequested_.exchange(false)) {
    reclaimOk_ = MemoryReclaim::ensurePsram(renderer, reclaimLargest_, reclaimTotal_, appId_.c_str());
    bobo::os::sem_give(reclaimDone_);
  }
  if (keyboardRequested_.exchange(false)) {
    auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, kbTitle_, kbText_, kKeyboardMax,
                                                             kbPassword_ ? InputType::Password : InputType::Text);
    if (!keyboard) {
      bobo::os::sem_give(keyboardDone_);
      return;
    }
    keyboardOpen_ = true;
    startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
      kbAccepted_ = !result.isCancelled;
      if (kbAccepted_) kbText_ = std::get<KeyboardResult>(result.data).text;
      keyboardOpen_ = false;
      bobo::os::sem_give(keyboardDone_);
    });
    return;
  }

  // A long Back press closes an app that ignores Back.
  if (mappedInput.isPressed(MappedInputManager::Button::Back)) {
    if (!backHeldSince_) backHeldSince_ = bobo::time::millis();
    if (bobo::time::millis() - backHeldSince_ > kForceExitHoldMs && !exitRequested_) {
      exitRequested_ = true;
      post({EV_EXIT, 0, 0, 0, 0, 0});
    }
  } else {
    backHeldSince_ = 0;
  }

  int x = 0, y = 0;
  if (mappedInput.wasScreenLongPress(x, y)) {
    post({EV_LONG_TAP, 0, x, y, 0, 0});
  } else if (mappedInput.wasScreenTapped(x, y) && !HeaderBackTapTarget::contains(x, y)) {
    post({EV_TAP, 0, x, y, 0, 0});
  }
  switch (mappedInput.wasSwipe()) {
    case MappedInputManager::SwipeDir::Left:
      post({EV_SWIPE, 0, 0, 0, -1, 0});
      break;
    case MappedInputManager::SwipeDir::Right:
      post({EV_SWIPE, 0, 0, 0, 1, 0});
      break;
    case MappedInputManager::SwipeDir::Up:
      post({EV_SWIPE, 0, 0, 0, 0, -1});
      break;
    case MappedInputManager::SwipeDir::Down:
      post({EV_SWIPE, 0, 0, 0, 0, 1});
      break;
    default:
      break;
  }
  using B = MappedInputManager::Button;
  static constexpr struct {
    B button;
    int code;
  } kButtons[] = {{B::Back, 1}, {B::Confirm, 2}, {B::Left, 3}, {B::Right, 4}, {B::Up, 5}, {B::Down, 6}};
  // A borrowed key arrives only as BOBO_EV_KEY; the others as before (API 1..7 apps see no change).
  postClaimedKeys();
  for (const auto& b : kButtons)
    if (!services_.claimsLegacy(mappedInput, static_cast<int>(b.button)) && mappedInput.wasReleased(b.button))
      post({EV_BUTTON, b.code, 0, 0, 0, 0});
}

void ElfAppActivity::render(RenderLock&&) {
  if (running_) {
    // Something covered the app (keyboard, a panel): it repaints itself.
    if (!firstRender_.exchange(false)) {
      covered_ = true;
      post({EV_REDRAW, 0, 0, 0, 0, 0});
    }
    return;
  }
  const auto* info = apps::registry().find(appId_);
  const auto& m = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, renderer.getScreenWidth(), m.headerHeight},
                 info ? info->label() : appId_.c_str());
  renderer.drawCenteredText(UI_10_FONT_ID, renderer.getScreenHeight() / 2,
                            error_.empty() ? tr(STR_LOADING) : error_.c_str());
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
