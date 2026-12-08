// Minimal platform seams for running the real OfficialMusicPicker on the host.
#pragma once
#include "RowPaint.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct Node {
  std::string name;
  bool dir = false;
  uint64_t size = 40;
  uint32_t modified = 10;
};
inline std::vector<Node> listing;
inline uint32_t now = 0;
inline unsigned long millis() { return now; }
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
constexpr int O_RDONLY = 0, UI_10_FONT_ID = 10, SMALL_FONT_ID = 8;
struct HalFile {
  Node* node = nullptr;
  size_t pos = 0;
  explicit operator bool() const { return node; }
  bool isDirectory() { return node->dir; }
  size_t getName(char* buf, size_t n) {
    const auto len = std::min(n - 1, node->name.size());
    memcpy(buf, node->name.data(), len);
    buf[len] = 0;
    return len;
  }
  // Like the real HalFile::close() (lib/hal/HalStorage.cpp asserts impl != nullptr): closing a handle that
  // was never opened is a crash on the device, so it is one here too (INT 2.6, 系统播放 crash).
  void close() {
    assert(node && "HalFile::close() on a handle that was never opened");
    node = nullptr;
  }
  HalFile openNextFile() { return node && node->dir && pos < listing.size() ? HalFile{&listing[pos++]} : HalFile{}; }
  uint64_t fileSize64() { return node->size; }
  uint32_t modificationTime() { return node->modified; }
};
inline struct StorageType {
  Node root{"Music", true};
  unsigned fileOpens = 0;
  bool musicMissing = false;  // a card without /Music: open() fails like SdFat (no handle)
  HalFile open(const char* path, int) {
    if (!strcmp(path, "/Music")) return musicMissing ? HalFile{} : HalFile{&root};
    ++fileOpens;
    for (auto& item : listing)
      if ("/Music/" + item.name == path) return {&item};
    return {};
  }
} Storage;
struct RenderLock {
  enum class Mode { Try };
  RenderLock() = default;
  explicit RenderLock(Mode) {}
  bool ownsLock() const { return true; }
};
struct MappedInputManager {
  enum class Button { Back, Confirm, Left, Right, Up, Down };
  int yTap = -1, btn = -1;
  bool wasReleased(Button b) { return btn == static_cast<int>(b); }
  bool wasScreenTapped(int& x, int& y) {
    x = 80;
    y = yTap;
    return y >= 0;
  }
};
struct HalDisplay {
  enum { FAST_REFRESH };
};
struct GfxRenderer : RowPaint {
  std::map<std::string, int> labels;
  void clearScreen() {
    static_cast<RowPaint&>(*this) = {};
    labels.clear();
  }
  int getScreenHeight() const { return 800; }
  int getScreenWidth() const { return 480; }
  int getLineHeight(int) const { return 20; }
  std::string truncatedText(int, const char* s, int) { return s; }
  void drawText(int, int, int y, const char* text, bool black = true) {
    recordText(y, text, black);
    labels[text] = y;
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
    static UITheme theme;
    return theme;
  }
  Metrics getMetrics() const { return {}; }
};
inline struct FixtureGui {
  void drawHeader(GfxRenderer&, Rect, const char*) {}
} GUI;
struct Activity {
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  Activity(const char*, GfxRenderer& g, MappedInputManager& m) : renderer(g), mappedInput(m) {}
  virtual ~Activity() = default;
  virtual void onEnter() {}
  virtual void onExit() {}
  virtual void loop() {}
  virtual void render(RenderLock&&) {}
  void requestUpdate() {}
  void finish() {}
};
template <class T, class... A>
auto makeUniqueNoThrow(A&&... args) {
  return std::make_unique<T>(std::forward<A>(args)...);
}
