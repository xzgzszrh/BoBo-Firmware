#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "services/ButtonService.h"

class MappedInputManager;

namespace apps {

// How the system opened an app (API 8): with a book it opens as reading engine, or from the
// 最近阅读 entry it put on the home page. Empty for a plain launch.
struct LaunchContext {
  std::string bookPath;   // the book this app opens as reading engine (TF card path)
  std::string ref;        // the app's stored position in it, or its home entry's ref
  bool fromHome = false;  // opened from its home entry
  bool any() const { return !bookPath.empty() || fromHome; }
};

// App-facing keys (bobo_app.h BOBO_KEY_*, the Lua names of keyName()).
enum : uint32_t {
  kKeyUp = 1u << 0,
  kKeyDown = 1u << 1,
  kKeyLeft = 1u << 2,
  kKeyRight = 1u << 3,
  kKeyConfirm = 1u << 4,
  kKeyPageBack = 1u << 5,
  kKeyPageForward = 1u << 6,
  kKeyAll = (1u << 7) - 1,
};
inline constexpr uint32_t kClaimNarrowBackEdge = 1u << 31;
const char* keyName(uint32_t key);   // "up" ... "page_forward"; "" for anything else
uint32_t keyFromName(const char* name);  // 0 when unknown

// Status codes shared by both runtimes (bobo_app.h BOBO_ERR_*, bobolua::Status).
enum : int { kOk = 0, kUnavailable = -1, kDenied = -2, kInvalid = -3, kBusy = -4, kIo = -5, kLimit = -6 };

// The API 8 services of one running app, shared by
// ElfAppActivity and LuaAppActivity: permissions, key claims, the book it was opened with,
// reading time and home-page books. Calls from the app task validate and queue; the screen's
// main loop applies them (drain(): RECENT_BOOKS, readingstats) and delivers key gestures.
class AppServices {
 public:
  AppServices(std::string appId, LaunchContext launch);

  // --- main task ---------------------------------------------------------------------------
  // At launch: the effective permissions, and a book opened as engine goes into 最近阅读.
  void begin();
  // Every pass of the screen and when it leaves: applies what the app queued.
  void drain();
  // The app left: its reading session ends, the rest of the queue is applied.
  void end();
  void buttonClaim(uint32_t& owner, uint16_t& keys, uint8_t& gestures) const;
  // The gestures of claimed keys this pass. key = kKey*, gesture = 1 << ButtonGesture.
  struct KeyEvent {
    uint32_t key;
    uint8_t gesture;
  };
  int pollKeys(const MappedInputManager& input, uint32_t nowMs, KeyEvent* out, int max);
  // True when a claimed key replaces the legacy event of this logical button
  // (MappedInputManager::Button value).
  bool claimsLegacy(const MappedInputManager& input, int button) const;
  // reading.stats: the app's text is on screen (its own say-so; the screen adds "in front").
  bool readingTextVisible() const { return readingOpen_.load() && readingVisible_.load(); }
  bool narrowBackEdge() const { return narrow_.load(); }

  // --- any task (the app task) ------------------------------------------------------------
  const std::string& appId() const { return appId_; }
  const LaunchContext& launch() const { return launch_; }
  bool permitted(uint32_t bit) const { return (perms_.load() & bit) != 0; }
  uint32_t permissions() const { return perms_.load(); }
  uint32_t claim(uint32_t keys, uint32_t gestures, const MappedInputManager& input);
  static uint32_t available(const MappedInputManager& input);
  static uint32_t gesturesFor(uint32_t key, const MappedInputManager& input);
  uint32_t claimedKeys() const { return claimKeys_.load(); }
  uint32_t claimedGestures() const { return claimGestures_.load(); }

  int bookPosition(const char* ref, int progress);
  // The book the app was opened with (reading engine): size, or a read at offset.
  int32_t bookSize() const;
  int bookRead(uint32_t offset, void* buf, size_t len) const;

  int readingBegin(const char* key, const char* title);
  int readingPage();
  int readingVisible(bool visible);
  int readingFinish();

  int homePut(const char* key, const char* title, const char* author, const char* ref, const char* cover,
              int progress);
  int homeRemove(const char* key);
  int homeClear();

  static constexpr size_t kMaxKeyBytes = 64;
  static constexpr size_t kMaxQueue = 24;

 private:
  enum class OpKind : uint8_t { Position, ReadBegin, ReadFinish, HomePut, HomeRemove, HomeClear };
  struct Op {
    OpKind kind;
    std::string a, b, c, d, e;  // per kind: key / title / author / ref / cover
    int n = -1;
  };
  int queue(Op op);

  const std::string appId_;
  const LaunchContext launch_;
  const uint32_t owner_;
  std::atomic<uint32_t> perms_{0};
  std::atomic<uint32_t> claimKeys_{0};       // app keys granted (kKey*)
  std::atomic<uint16_t> claimRoles_{0};      // ButtonService roles behind them
  std::atomic<uint8_t> claimGestures_{0};
  std::atomic<bool> narrow_{false};
  std::atomic<bool> readingOpen_{false};
  std::atomic<bool> readingVisible_{false};
  std::string readingKey_;  // main task: the readingstats key open now
  std::mutex mutex_;
  std::vector<Op> ops_;
  uint32_t inputEpoch_ = 0;
  bobo::svc::KeyGestureTracker trackers_[5];  // Up, Down, Left, Right, Confirm (host-delivered)
};

}  // namespace apps
