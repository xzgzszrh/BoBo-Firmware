#include "AppServices.h"

#include <Logging.h>
#include <bobo/storage.h>
#include <strings.h>

#include <cstring>
#include <utility>

#include "AppGrants.h"
#include "AppRegistry.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "reading/ReadingStats.h"

namespace apps {
namespace {

using bobo::svc::ButtonGesture;
using bobo::svc::ButtonKey;
using bobo::svc::ButtonMask;
using bobo::svc::GestureMask;
using bobo::svc::mask;

uint32_t newOwner() {
  static std::atomic<uint32_t> next{0x41500000};  // 'AP' sessions; zero means no owner
  uint32_t id;
  do { id = next.fetch_add(1, std::memory_order_relaxed); } while (!id);
  return id;
}

constexpr ButtonMask kSide = mask(ButtonKey::Up) | mask(ButtonKey::Down);

bool validKey(const char* key) {
  const size_t n = key ? strlen(key) : 0;
  if (n == 0 || n > AppServices::kMaxKeyBytes) return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = key[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
          c == '-' || c == ':' || c == '/'))
      return false;
  }
  return true;
}

// A 1-bit BMP of the app's own folder ("user/c1.bmp"): the rules of bobo_file_*.
bool validCover(const char* name) {
  const size_t n = name ? strlen(name) : 0;
  if (n == 0) return true;
  if (n > 96 || name[0] == '/' || strstr(name, "..")) return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = name[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
          c == '-' || c == '/'))
      return false;
  }
  return n > 4 && strcasecmp(name + n - 4, ".bmp") == 0;
}

bool fits(const char* s, const size_t maxBytes) { return !s || strlen(s) <= maxBytes; }

ButtonMask rolesOf(const uint32_t keys) {
  ButtonMask roles = 0;
  if (keys & (kKeyUp | kKeyPageBack | kKeyPageForward)) roles |= mask(ButtonKey::Up);
  if (keys & (kKeyDown | kKeyPageBack | kKeyPageForward)) roles |= mask(ButtonKey::Down);
  if (keys & kKeyLeft) roles |= mask(ButtonKey::Left);
  if (keys & kKeyRight) roles |= mask(ButtonKey::Right);
  if (keys & kKeyConfirm) roles |= mask(ButtonKey::Confirm);
  return roles;
}

// The keys a lent set of roles serves.
uint32_t keysOf(const uint32_t wanted, const ButtonMask lent) {
  uint32_t keys = 0;
  if ((wanted & kKeyUp) && (lent & mask(ButtonKey::Up))) keys |= kKeyUp;
  if ((wanted & kKeyDown) && (lent & mask(ButtonKey::Down))) keys |= kKeyDown;
  if ((lent & kSide) == kSide) keys |= wanted & (kKeyPageBack | kKeyPageForward);
  if ((wanted & kKeyLeft) && (lent & mask(ButtonKey::Left))) keys |= kKeyLeft;
  if ((wanted & kKeyRight) && (lent & mask(ButtonKey::Right))) keys |= kKeyRight;
  if ((wanted & kKeyConfirm) && (lent & mask(ButtonKey::Confirm))) keys |= kKeyConfirm;
  return keys;
}

// The app key a side-key gesture stands for: its page role when the app claimed the page keys.
uint32_t sideKey(const MappedInputManager& input, const bool up, const uint32_t claimed) {
  if (claimed & (kKeyPageBack | kKeyPageForward)) {
    const uint32_t page = input.sidePageRole(up) < 0 ? kKeyPageBack : kKeyPageForward;
    if (claimed & page) return page;
  }
  const uint32_t plain = up ? kKeyUp : kKeyDown;
  return (claimed & plain) ? plain : 0;
}

}  // namespace

const char* keyName(const uint32_t key) {
  switch (key) {
    case kKeyUp:
      return "up";
    case kKeyDown:
      return "down";
    case kKeyLeft:
      return "left";
    case kKeyRight:
      return "right";
    case kKeyConfirm:
      return "confirm";
    case kKeyPageBack:
      return "page_back";
    case kKeyPageForward:
      return "page_forward";
    default:
      return "";
  }
}

uint32_t keyFromName(const char* name) {
  if (!name) return 0;
  for (uint32_t k = 1; k <= kKeyPageForward; k <<= 1)
    if (!strcmp(keyName(k), name)) return k;
  return 0;
}

AppServices::AppServices(std::string appId, LaunchContext launch)
    : appId_(std::move(appId)), launch_(std::move(launch)), owner_(newOwner()) {}

void AppServices::begin() {
  perms_.store(perms::effectiveFor(appId_));
  if (launch_.bookPath.empty()) return;
  // Opened as reading engine: the book goes into 最近阅读 and remembers this engine.
  const RecentBook* known = RECENT_BOOKS.find(launch_.bookPath);
  std::string title = known ? known->title : std::string();
  if (title.empty()) {
    const size_t slash = launch_.bookPath.find_last_of('/');
    title = launch_.bookPath.substr(slash == std::string::npos ? 0 : slash + 1);
    const size_t dot = title.find_last_of('.');
    if (dot != std::string::npos && dot > 0) title.resize(dot);
  }
  RECENT_BOOKS.addEngineBook(launch_.bookPath, title, known ? known->author : std::string(), std::string(), appId_);
  LOG_INF("APPS", "%s opens %s as reading engine", appId_.c_str(), launch_.bookPath.c_str());
}

void AppServices::drain() {
  std::vector<Op> ops;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ops_.empty()) return;
    ops.swap(ops_);
  }
  for (Op& op : ops) {
    switch (op.kind) {
      case OpKind::Position:
        RECENT_BOOKS.setEnginePosition(launch_.bookPath, appId_, op.d, op.n);
        break;
      case OpKind::ReadBegin:
        if (!readingKey_.empty()) readingstats::closeBook(readingKey_.c_str());
        readingKey_ = readingstats::bookKeyForApp(appId_, op.a);
        readingstats::openBook(readingKey_.c_str(), op.b.c_str());
        break;
      case OpKind::ReadFinish:
        if (!readingKey_.empty()) readingstats::closeBook(readingKey_.c_str());
        readingKey_.clear();
        break;
      case OpKind::HomePut: {
        RecentBook entry;
        entry.title = std::move(op.b);
        entry.author = std::move(op.c);
        entry.ref = std::move(op.d);
        entry.progress = op.n;
        if (!op.e.empty()) {
          const std::string cover = appFile(appId_, op.e.c_str());
          if (bobo::storage::exists(cover.c_str())) entry.coverBmpPath = cover;
        }
        RECENT_BOOKS.putAppBook(appId_, op.a, std::move(entry));
        break;
      }
      case OpKind::HomeRemove:
        RECENT_BOOKS.removeAppBook(appId_, op.a);
        break;
      case OpKind::HomeClear:
        RECENT_BOOKS.clearAppBooks(appId_);
        break;
    }
  }
}

void AppServices::end() {
  readingOpen_.store(false);
  readingVisible_.store(false);
  drain();
  if (!readingKey_.empty()) readingstats::closeBook(readingKey_.c_str());
  readingKey_.clear();
  claimKeys_.store(0);
  claimRoles_.store(0);
  claimGestures_.store(0);
}

void AppServices::buttonClaim(uint32_t& owner, uint16_t& keys, uint8_t& gestures) const {
  keys = claimRoles_.load();
  gestures = claimGestures_.load();
  owner = keys ? owner_ : 0;
}

int AppServices::queue(Op op) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (ops_.size() >= kMaxQueue) return kLimit;
  ops_.push_back(std::move(op));
  return kOk;
}

uint32_t AppServices::claim(const uint32_t keys, const uint32_t gestures, const MappedInputManager& input) {
  const GestureMask g = static_cast<GestureMask>(gestures & bobo::svc::AllGestures);
  if (!permitted(perms::kButtons)) {
    claimKeys_.store(0);
    claimRoles_.store(0);
    claimGestures_.store(0);
    narrow_.store(false);
    return 0;
  }
  const uint32_t wanted = keys & kKeyAll;
  const ButtonMask lent = input.buttonPolicy().lendable(rolesOf(wanted), g);
  const uint32_t granted = keysOf(wanted, lent);
  claimRoles_.store(rolesOf(granted));
  claimGestures_.store(granted ? g : 0);
  claimKeys_.store(granted);
  narrow_.store((keys & kClaimNarrowBackEdge) != 0);
  return granted;
}

uint32_t AppServices::available(const MappedInputManager& input) {
  return keysOf(kKeyAll, input.buttonPolicy().lendable(rolesOf(kKeyAll), bobo::svc::AllGestures));
}

uint32_t AppServices::gesturesFor(const uint32_t key, const MappedInputManager& input) {
  const auto& policy = input.buttonPolicy();
  switch (key) {
    case kKeyUp:
      return policy.lendableGestures(ButtonKey::Up);
    case kKeyDown:
      return policy.lendableGestures(ButtonKey::Down);
    case kKeyPageBack:
    case kKeyPageForward:
      return policy.lendableGestures(ButtonKey::Up) & policy.lendableGestures(ButtonKey::Down);
    case kKeyLeft:
      return policy.lendableGestures(ButtonKey::Left);
    case kKeyRight:
      return policy.lendableGestures(ButtonKey::Right);
    case kKeyConfirm:
      return policy.lendableGestures(ButtonKey::Confirm);
    default:
      return 0;
  }
}

int AppServices::pollKeys(const MappedInputManager& input, const uint32_t now, KeyEvent* out, const int max) {
  using B = MappedInputManager::Button;
  const uint32_t claimed = claimKeys_.load();
  const uint32_t epoch = input.appInputEpoch(owner_);
  if (!claimed || epoch != inputEpoch_) {
    for (auto& t : trackers_) t.reset();
    inputEpoch_ = epoch;
  }
  if (!claimed || !epoch) return 0;
  int n = 0;
  // Up/Down: sampled and classified by ButtonService (its App scene owns them while lent).
  bobo::svc::ButtonEvent ev{};
  while (n < max && input.takeAppButton(owner_, ev)) {
    const uint32_t key = sideKey(input, ev.source == ButtonKey::Up, claimed);
    if (key) out[n++] = KeyEvent{key, bobo::svc::gestureBit(ev.gesture)};
  }
  // Keys the host delivers itself: Confirm, front Left/Right (and Up/Down where they are not sampled).
  struct Hosted {
    ButtonKey role;
    B button;
    uint8_t slot;
  };
  static constexpr Hosted kHosted[] = {{ButtonKey::Up, B::Up, 0},
                                       {ButtonKey::Down, B::Down, 1},
                                       {ButtonKey::Left, B::Left, 2},
                                       {ButtonKey::Right, B::Right, 3},
                                       {ButtonKey::Confirm, B::Confirm, 4}};
  for (const Hosted& h : kHosted) {
    const bool side = h.role == ButtonKey::Up || h.role == ButtonKey::Down;
    const GestureMask g = input.buttonPolicy().claimed(h.role);
    if (!g) {
      trackers_[h.slot].reset();
      continue;
    }
    ButtonGesture got[2];
    const auto edges = input.hostedAppEdges(h.button);
    const int c = trackers_[h.slot].step(now, edges.pressed, edges.released, edges.held, g, got);
    for (int i = 0; i < c && n < max; ++i) {
      uint32_t key = 0;
      if (side)
        key = sideKey(input, h.role == ButtonKey::Up, claimed);
      else if (h.role == ButtonKey::Left)
        key = claimed & kKeyLeft;
      else if (h.role == ButtonKey::Right)
        key = claimed & kKeyRight;
      else
        key = claimed & kKeyConfirm;
      if (key) out[n++] = KeyEvent{key, bobo::svc::gestureBit(got[i])};
    }
  }
  return n;
}

bool AppServices::claimsLegacy(const MappedInputManager& input, const int button) const {
  using B = MappedInputManager::Button;
  if (!claimKeys_.load()) return false;
  const auto& policy = input.buttonPolicy();
  switch (static_cast<B>(button)) {
    case B::Confirm:
      return policy.claimed(ButtonKey::Confirm) != 0;
    case B::Left:
      return policy.claimed(ButtonKey::Left) != 0;
    case B::Right:
      return policy.claimed(ButtonKey::Right) != 0;
    case B::Up:
      return policy.claimed(ButtonKey::Up) != 0;
    case B::Down:
      return policy.claimed(ButtonKey::Down) != 0;
    default:
      return false;
  }
}

int AppServices::bookPosition(const char* ref, const int progress) {
  if (!permitted(perms::kReaderEngine)) return kDenied;
  if (launch_.bookPath.empty()) return kUnavailable;
  if (!fits(ref, recentbooks::kMaxRefBytes) || progress < -1 || progress > 100) return kInvalid;
  Op op{OpKind::Position};
  op.d = ref ? ref : "";
  op.n = progress;
  return queue(std::move(op));
}

int32_t AppServices::bookSize() const {
  if (!permitted(perms::kReaderEngine)) return kDenied;
  if (launch_.bookPath.empty()) return kUnavailable;
  bobo::storage::File file = bobo::storage::open(launch_.bookPath.c_str(), O_RDONLY);
  if (!file || file.isDirectory()) return kIo;
  return static_cast<int32_t>(file.fileSize());
}

int AppServices::bookRead(const uint32_t offset, void* buf, const size_t len) const {
  if (!permitted(perms::kReaderEngine)) return kDenied;
  if (launch_.bookPath.empty()) return kUnavailable;
  if (!buf) return kInvalid;
  bobo::storage::File file = bobo::storage::open(launch_.bookPath.c_str(), O_RDONLY);
  if (!file || file.isDirectory()) return kIo;
  if (offset > file.fileSize()) return kInvalid;
  if (!file.seek(offset)) return kIo;
  size_t got = 0;
  while (got < len) {
    const int r = file.read(static_cast<uint8_t*>(buf) + got, len - got);
    if (r < 0) return kIo;
    if (r == 0) break;
    got += static_cast<size_t>(r);
  }
  return static_cast<int>(got);
}

int AppServices::readingBegin(const char* key, const char* title) {
  if (!permitted(perms::kReadingStats)) return kDenied;
  if (!validKey(key)) return kInvalid;
  Op op{OpKind::ReadBegin};
  op.a = key;
  op.b = title ? title : "";
  const int st = queue(std::move(op));
  if (st == kOk) {
    readingOpen_.store(true);
    readingVisible_.store(false);
  }
  return st;
}

int AppServices::readingPage() {
  if (!permitted(perms::kReadingStats)) return kDenied;
  if (!readingOpen_.load()) return kUnavailable;
  readingstats::notePage();  // any task
  return kOk;
}

int AppServices::readingVisible(const bool visible) {
  if (!permitted(perms::kReadingStats)) return kDenied;
  if (!readingOpen_.load()) return kUnavailable;
  readingVisible_.store(visible);
  return kOk;
}

int AppServices::readingFinish() {
  if (!permitted(perms::kReadingStats)) return kDenied;
  if (!readingOpen_.exchange(false)) return kOk;
  readingVisible_.store(false);
  return queue(Op{OpKind::ReadFinish});
}

int AppServices::homePut(const char* key, const char* title, const char* author, const char* ref, const char* cover,
                         const int progress) {
  if (!permitted(perms::kHomeBooks)) return kDenied;
  if (!validKey(key) || !title || !title[0] || !fits(title, 120) || !fits(author, 80) ||
      !fits(ref, recentbooks::kMaxRefBytes) || !validCover(cover) || progress < -1 || progress > 100)
    return kInvalid;
  Op op{OpKind::HomePut};
  op.a = key;
  op.b = title;
  op.c = author ? author : "";
  op.d = ref ? ref : "";
  op.e = cover ? cover : "";
  op.n = progress;
  return queue(std::move(op));
}

int AppServices::homeRemove(const char* key) {
  if (!permitted(perms::kHomeBooks)) return kDenied;
  if (!validKey(key)) return kInvalid;
  Op op{OpKind::HomeRemove};
  op.a = key;
  return queue(std::move(op));
}

int AppServices::homeClear() {
  if (!permitted(perms::kHomeBooks)) return kDenied;
  return queue(Op{OpKind::HomeClear});
}

}  // namespace apps
