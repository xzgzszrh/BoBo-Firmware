#pragma once
// Only platform seams. Storage rejects podcast I/O outside a scheduled worker.
#include "RowPaint.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

inline bool inWorker = false, failRename = false, failCreate = false;
inline void (*pendingFn)(void*) = nullptr;
inline void* pendingArg = nullptr;
constexpr int pdPASS = 1;
inline int xTaskCreate(void (*fn)(void*), const char*, int, void* arg, int, void*) {
  assert(!inWorker && !pendingFn);
  if (failCreate) return 0;
  pendingArg = arg;
  pendingFn = fn;
  return pdPASS;
}
inline void runTask() {
  assert(pendingFn);
  inWorker = true;
  std::exchange(pendingFn, nullptr)(pendingArg);
  inWorker = false;
}
inline void vTaskDelete(void*) { assert(inWorker); }
constexpr int MALLOC_CAP_SPIRAM = 1, MALLOC_CAP_8BIT = 2;
inline void* heap_caps_malloc(size_t n, int) { return malloc(n); }
inline void* heap_caps_realloc(void* p, size_t n, int) { return realloc(p, n); }
inline void heap_caps_free(void* p) { free(p); }
struct HalMemory {
  static auto allocatePsram(size_t n) { return std::make_unique<uint8_t[]>(n); }
};
extern "C" unsigned char* SHA256(const unsigned char*, size_t, unsigned char*);
namespace crypto {
constexpr size_t SHA256_SIZE = 32;
inline bool sha256(const void* data, size_t n, uint8_t* digest) {
  return SHA256(static_cast<const uint8_t*>(data), n, digest);
}
}  // namespace crypto
namespace bobocloud {
inline std::string key = "id:account-A";
inline uint32_t gen = 1;
inline uint32_t accountGeneration() { return gen; }
inline std::string accountKey() {
  assert(inWorker);
  return key;
}
}  // namespace bobocloud
namespace sdpaths {
inline constexpr const char* kDataDir = "/.bobo";
inline constexpr const char* kPublicMediaSlots[] = {"/.bobo/pub0", "/.bobo/pub1", "/.bobo/pub2"};
inline constexpr const char* kPublicMediaTemp = "/.bobo/pub.tmp";
}  // namespace sdpaths
struct String : std::string {
  bool reserve(size_t n) {
    std::string::reserve(n);
    return true;
  }
  bool concat(const char* p, size_t n) {
    append(p, n);
    return true;
  }
};
inline unsigned publicReads = 0;
constexpr int O_RDONLY = 0;
inline std::map<std::string, std::vector<uint8_t>> files;
struct HalFile {
  std::vector<uint8_t>* data = nullptr;
  size_t pos = 0;
  explicit operator bool() const { return data; }
  bool close() {
    data = nullptr;
    return true;
  }
  size_t size() { return data->size(); }
  uint64_t fileSize64() { return data->size(); }
  bool isDirectory() { return false; }
  uint32_t modificationTime() { return 0; }
  size_t getName(char*, size_t) { return 0; }
  HalFile openNextFile() { return {}; }
  int read(void* buf, size_t n) {
    assert(inWorker);
    n = std::min(n, data->size() - pos);
    memcpy(buf, data->data() + pos, n);
    pos += n;
    return n;
  }
  size_t write(const uint8_t* p, size_t n) {
    assert(inWorker);
    data->insert(data->end(), p, p + n);
    return n;
  }
};
inline struct Store {
  bool ready() {
    assert(inWorker);
    return true;
  }
  bool exists(const char* p) {
    assert(inWorker);
    return !strcmp(p, sdpaths::kDataDir) || files.count(p);
  }
  size_t readFileToBuffer(const char* p, char* out, size_t size) {
    assert(inWorker && size);
    if (!files.count(p)) return 0;
    const auto& d = files.at(p);
    const size_t n = std::min(size - 1, d.size());
    memcpy(out, d.data(), n);
    out[n] = 0;
    return n;
  }
  bool writeFile(const char* p, const String& s) {
    assert(inWorker);
    files[p] = {s.begin(), s.end()};
    return true;
  }
  bool replaceFile(const char* src, const char* dst) {
    remove(dst);
    return rename(src, dst);
  }
  bool openFileForRead(const char*, const char* p, HalFile& f) {
    ++publicReads;
    f = open(p, O_RDONLY);
    return bool(f);
  }
  HalFile open(const char* p, int) {
    if (!strcmp(p, "/Music")) return {};  // entry must work even without a music library
    assert(inWorker);
    return files.count(p) ? HalFile{&files.at(p)} : HalFile{};
  }
  bool openFileForWrite(const char*, const std::string& p, HalFile& f) {
    assert(inWorker);
    files[p].clear();
    f = {&files[p]};
    return true;
  }
  bool remove(const char* p) {
    assert(inWorker);
    return files.erase(p);
  }
  bool rename(const char* src, const char* dst) {
    assert(inWorker);
    if (failRename || files.count(dst)) return false;
    files[dst] = files.at(src);
    files.erase(src);
    return true;
  }
} Storage;

struct RenderLock {
  enum class Mode { Try };
  RenderLock() { assert(!inWorker); }
  explicit RenderLock(Mode) {}
  bool ownsLock() const { return true; }
};
struct MappedInputManager {
  enum class Button { Back, Confirm, Left, Right, Up, Down };
  int tap = -1, key = -1;
  bool wasReleased(Button b) { return key == static_cast<int>(b); }
  bool wasScreenTapped(int& x, int& y) {
    x = 80;
    y = tap;
    return y >= 0;
  }
};
constexpr int UI_10_FONT_ID = 10, SMALL_FONT_ID = 8;
inline unsigned long millis() { return 100; }
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
struct HalDisplay {
  enum { FAST_REFRESH };
};
struct GfxRenderer : RowPaint {
  std::map<std::string, int> labels;
  void clearScreen() {
    assert(!inWorker);
    static_cast<RowPaint&>(*this) = {};
    labels.clear();
  }
  int getScreenWidth() { return 480; }
  int getScreenHeight() { return 800; }
  int getLineHeight(int) { return 20; }
  std::string truncatedText(int, const char* s, int) { return s; }
  void drawText(int, int, int y, const char* s, bool black = true) {
    recordText(y, s, black);
    labels[s] = y;
  }
  void displayBuffer(int) {}
};
struct Rect {
  int x, y, w, h;
};
struct UITheme {
  struct Metrics {
    int topPadding = 20, headerHeight = 50, contentSidePadding = 24;
  };
  static UITheme& getInstance() {
    static UITheme t;
    return t;
  }
  Metrics getMetrics() const { return {}; }
  void drawHeader(GfxRenderer&, Rect, const char*) {}
};
#define GUI UITheme::getInstance()
struct Activity {
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  Activity(const char*, GfxRenderer& r, MappedInputManager& i) : renderer(r), mappedInput(i) {}
  virtual ~Activity() = default;
  virtual void onEnter() {}
  virtual void onExit() {}
  virtual void loop() {}
  virtual void render(RenderLock&&) {}
  virtual bool preventAutoSleep() { return false; }
  void requestUpdate() {}
  void finish() {}
};
inline struct Manager {
  std::unique_ptr<Activity> next;
  void pushActivity(std::unique_ptr<Activity>&& a) { next = std::move(a); }
} activityManager;
template <class T, class... A>
auto makeUniqueNoThrow(A&&... a) {
  return std::make_unique<T>(std::forward<A>(a)...);
}
