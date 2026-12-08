// Host doubles for book-open navigation. routes.inc contains the production method bodies, not a second router.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "Utf8.h"
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#define LOG_INF(...) ((void)0)

using Events = std::vector<std::string>;
Events events;
bool freshHeapNeeded = false, failFactory = false, rejectGrant = false, asleep = false;
int lockDepth = 0;
struct RenderLock {
  RenderLock() { ++lockDepth; }
  ~RenderLock() { --lockDepth; }
};
enum { UI_12_FONT_ID, STR_OPENING_BOOK, STR_OPENING_BOOK_FMT, STR_ENGINE_SYSTEM, STR_ENGINE_OPEN_WITH };
namespace EpdFontFamily { enum Style { BOLD, REGULAR }; }
struct UITheme {
  int contentSidePadding = 2, popupMarginX = 2, popupFrameThickness = 1;
  bool popupTextBold = false;
  static UITheme& getInstance() { static UITheme t; return t; }
  const UITheme& getMetrics() const { return *this; }
};
struct Display {
  bool available = true;
  bool hasFrameBuffer() const { return available; }
  int getScreenWidth() const { return 42; }  // 32 columns for the popup text after margins
  // Monospace ASCII in this host fixture: one column per byte.
  int getTextWidth(int, const char* text, EpdFontFamily::Style) const { return static_cast<int>(strlen(text)); }
  std::string truncatedText(int, const char* text, int width, EpdFontFamily::Style) const {
    assert(width == 32 - 10 && strlen(text) < 128);
    const std::string s(text);
    return static_cast<int>(s.size()) <= width ? s : s.substr(0, width - 1) + "~";
  }
};
const char* tr(int id) {
  switch (id) {
    case STR_OPENING_BOOK: return "Opening...";
    case STR_OPENING_BOOK_FMT: return "Open <%s>...";  // the format is 10 columns without a title
    case STR_ENGINE_SYSTEM: return "System";
    case STR_ENGINE_OPEN_WITH: return "Open with";
  }
  assert(false);
  return "";
}
std::string shownText;
struct {
  void drawPopup(Display&, const char* text) { assert(lockDepth); shownText = text; events.emplace_back("visible"); }
} GUI;
namespace readerperf { void noteOpenRequested() {} }
// API 8 reading engines. Paths under /engine/ are engine-only files, /pick/ asks 打开方式,
// /app/ has a saved engine choice; everything else is a system format with no preference.
bool interactiveScreen = false, weReadInstalled = true;
namespace reading {
void noteLocalBookOpened(const std::string& path) { events.push_back("local:" + path); }
bool bookPathAvailable(const std::string& path) { return path != "/gone.epub"; }
bool isWeReadBookPath(const std::string& path) { return path.rfind("/WeRead/", 0) == 0; }
void openLocalBook(const std::string& path, const std::string& engine = "");
}
namespace weread { bool installed() { return weReadInstalled; } }
namespace comic { bool isImageFolder(const std::string& path) { return path == "/engine/images"; } }
namespace apps {
namespace engines {
inline constexpr const char* kOpenWith = "?";
inline constexpr const char* kSystem = "system";
enum class Route { System, App, Choose };
struct Decision { Route route; std::string appId; };
struct Candidate {
  bool usable = true;
  std::string label = "Engine", appId = "engine.app";
  bool handles(const std::string&) const { return true; }
};
std::string formatOf(const std::string& path) { return path; }
bool engineOnly(const std::string& format) { return format.rfind("/engine/", 0) == 0; }
bool systemFormat(const std::string& format) { return !engineOnly(format); }
std::string choiceFor(const std::string& format) { return format.rfind("/app/", 0) == 0 ? "engine.app" : ""; }
bool engineBookFile(const std::string&) { return true; }
std::vector<Candidate> installed() { return {Candidate{}}; }
Decision pick(const std::string& format, const std::string& engine, const std::string& saved,
              const std::vector<Candidate>&) {
  if (engine == kSystem) return {Route::System, {}};
  if (!engine.empty() && engine != kOpenWith) return {Route::App, engine};
  if (!saved.empty()) return {Route::App, saved};
  if (format.rfind("/pick/", 0) == 0 || engineOnly(format)) return {Route::Choose, {}};
  return {Route::System, {}};
}
}  // namespace engines
struct App { std::string id = "engine.app"; };
struct Registry {
  const App* find(const std::string& id) const { static App app; return id == app.id ? &app : nullptr; }
};
Registry& registry() { static Registry r; return r; }
struct LaunchContext { std::string bookPath; std::string ref; };
struct AppScreen {};
std::unique_ptr<AppScreen> makeAppActivity(const App&, Display&, int, LaunchContext launch) {
  events.push_back("app:" + launch.bookPath);
  return std::make_unique<AppScreen>();
}
}  // namespace apps
struct RecentEntry { std::string app, ref; };
struct { const RecentEntry* find(const std::string&) const { return nullptr; } } RECENT_BOOKS;
struct MenuResult { int action; };
struct ActivityResult { bool isCancelled = false; std::variant<std::monostate, MenuResult> data; };
struct ChoiceActivity {
  ChoiceActivity(Display&, int, const char*, const char*, std::vector<std::string> labels, int) {
    events.push_back("choose:" + std::to_string(labels.size()));
  }
};
template <typename T, typename... Args>
std::unique_ptr<T> makeUniqueNoThrow(Args&&... args) {
  return std::unique_ptr<T>(new (std::nothrow) T(std::forward<Args>(args)...));
}
struct Screen {
  std::string name = "Home";
  std::function<void(const ActivityResult&)> pending;
  void startActivityForResult(std::unique_ptr<ChoiceActivity>, std::function<void(const ActivityResult&)> done) {
    pending = std::move(done);
  }
};
Screen screen;
namespace WeReadSession {
bool active() { return false; }
bool needsFreshHeap() { return freshHeapNeeded; }
}
namespace WeReadStore {
bool findBookIdForPath(const std::string&, char*, size_t) { events.emplace_back("lookup"); return false; }
std::string bookDirectory(const char*) { return {}; }
}
struct { std::string openEpubPath; void saveToFile() {} } APP_STATE;
struct Restart {};
void silentRestartToReader() { events.emplace_back("restart"); throw Restart{}; }
namespace bobo::storage { bool exists(const char*) { return false; } }
namespace bobo::time { unsigned millis() { return 1; } }
unsigned s_sessionDeferUntil = 0;
namespace bobo::svc {
enum class Result { Ok, Failed };
enum class ReaderOutcome { Failed };
enum class ReaderWake { SilentReader };
struct ReaderKey { int caller; };
struct ReaderBook { std::string path = "secret"; int source = 0; };
struct Navigation {
  Result claim(ReaderKey&, ReaderBook&) { return rejectGrant ? Result::Failed : Result::Ok; }
  Result park(ReaderWake) { events.emplace_back("park"); return Result::Ok; }
  void discard(int) {}
  void finish(ReaderKey, ReaderOutcome, int, bool) { events.emplace_back("fail"); }
  int checkpointPercent() { return -1; }
};
Navigation& systemReader() { static Navigation nav; return nav; }
}
struct ReaderActivity {
  static std::unique_ptr<ReaderActivity> create(Display&, int, std::string path, bool) {
    events.push_back("factory:" + path); return failFactory ? nullptr : std::make_unique<ReaderActivity>();
  }
  void bindGrant(bobo::svc::ReaderKey, int, int) { events.emplace_back("bind"); }
};
enum class MainTab { None };
struct ActivityManager {
  Display renderer;
  int mappedInput = 0;
  const void* lastRenderedActivity = this;
  Screen* currentActivity = nullptr;
  MainTab readerReturnTab_ = MainTab::None;
  bool readerReturnTop_ = false, readerReturnBoBo_ = false;
  struct { bool load() const { return asleep; } } sleeping_;
  void (*restartGrantedReader_)() = silentRestartToReader;
  bool sleeping() const { return asleep; }
  void rememberReaderReturn() {}
  void requestUpdate() { events.emplace_back("repaint"); }
  void goHome() { events.emplace_back("home"); }
  void replaceActivity(std::unique_ptr<ReaderActivity>) { events.emplace_back("enter"); }
  void pushActivity(std::unique_ptr<apps::AppScreen>) { events.emplace_back("push"); }
  enum class ReaderEntry { Open, LocalLibrary, KeepFrame };
  void showBookOpening(const char* title = nullptr);
  void goToReader(std::string, bool = false, ReaderEntry = ReaderEntry::Open, const char* title = nullptr,
                  const std::string& engine = "");
  void goToReader(std::string path, const bool fast, const std::string& engine) {
    goToReader(std::move(path), fast, ReaderEntry::Open, nullptr, engine);
  }
  bool launchGrantedReader(bool);
} activityManager;

#include "routes.inc"

void expect(Events expected) {
  if (events != expected) {
    for (const auto& e : events) fprintf(stderr, "  got: %s\n", e.c_str());
  }
  assert(events == expected);
  events.clear();
}
int main() {
  auto& m = activityManager;
  asleep = true; m.showBookOpening(); expect({});
  asleep = false; m.renderer.available = false; m.showBookOpening(); expect({});
  m.renderer.available = true;
  m.goToReader(""); expect({"home"});
  m.goToReader("/gone.epub"); expect({"home"});
  reading::openLocalBook(""); expect({});
  // The wait message names the book: a caller's title, else the file name without its extension.
  const std::pair<const char*, const char*> shown[] = {
      {"/books/cached.epub", "Open <cached>..."},      {"cold.txt", "Open <cold>..."},
      {"/Comics/comic.cbz", "Open <comic>..."},       {"/Comics/image-folder", "Open <image-folder>..."},
      {"/books/.hidden.epub", "Opening..."},
      {"/books/a-really-long-file-name-of-a-novel.txt", "Open <a-really-long-file-na~>..."},
  };
  for (const auto& [path, text] : shown) {
    m.goToReader(path, true); expect({"visible", std::string("factory:") + path, "enter"});
    assert(shownText == text);
  }
  // 微信读书's private copy: looked up, never named by its cache marker.
  m.goToReader("/WeRead/123/reader.bobo", true); expect({"visible", "lookup", "factory:/WeRead/123/reader.bobo", "enter"});
  assert(shownText == "Opening...");
  m.goToReader("/books/x.epub", true, ActivityManager::ReaderEntry::Open, "Title\nOne");
  expect({"visible", "factory:/books/x.epub", "enter"});
  assert(shownText == "Open <Title One>...");  // control characters never reach the panel
  reading::openLocalBook("novel"); expect({"visible", "local:novel", "factory:novel", "enter"});
  assert(shownText == "Open <novel>...");
  shownText.clear();
  m.goToReader("resume", false, ActivityManager::ReaderEntry::KeepFrame); expect({"factory:resume", "enter"});
  assert(shownText.empty());

  // API 8 reading engines (interactive screen): no wait message for a book an engine takes.
  m.currentActivity = &screen;
  reading::openLocalBook("/app/novel.epub"); expect({"app:/app/novel.epub", "local:/app/novel.epub", "push"});
  m.goToReader("/app/novel.epub", true); expect({"app:/app/novel.epub", "push"});  // not a library open
  m.goToReader("/engine/a.pdf", true); expect({"choose:1"});
  screen.pending({false, MenuResult{0}}); expect({"app:/engine/a.pdf", "local:/engine/a.pdf", "push"});
  // 打开方式 from the library, cancelled: nothing recorded, nothing drawn.
  reading::openLocalBook("/pick/b.epub", apps::engines::kOpenWith); expect({"choose:2"});
  screen.pending({true, {}}); expect({});
  // ... then the system reader: the wait message and the library record follow the pick.
  reading::openLocalBook("/pick/b.epub", apps::engines::kOpenWith); expect({"choose:2"});
  screen.pending({false, MenuResult{0}}); expect({"visible", "local:/pick/b.epub", "factory:/pick/b.epub", "enter"});
  // An engine-only file nobody can open: no wait message, no reader; an image folder is a system comic.
  m.currentActivity = nullptr;
  m.goToReader("/engine/b.pdf", true); expect({"home"});
  m.goToReader("/engine/images", true); expect({"visible", "factory:/engine/images", "enter"});
  m.currentActivity = &screen;
  m.goToReader("/engine/b.pdf", true, apps::engines::kSystem); expect({});  // stays on the current screen
  m.currentActivity = nullptr;

  freshHeapNeeded = true;
  try { m.goToReader("novel"); } catch (Restart&) {}
  expect({"visible", "restart"});
  try { m.launchGrantedReader(false); } catch (Restart&) {}
  expect({"visible", "park", "restart"});
  freshHeapNeeded = false;
  assert(m.launchGrantedReader(false)); expect({"visible", "factory:secret", "bind", "enter"});
  assert(shownText == "Opening...");  // a granted book's path is never shown
  assert(m.launchGrantedReader(true)); expect({"factory:secret", "bind", "enter"});
  rejectGrant = true;
  assert(!m.launchGrantedReader(false)); expect({});
  rejectGrant = false;
  failFactory = true;
  m.lastRenderedActivity = &m;
  m.goToReader("novel"); expect({"visible", "factory:novel", "repaint"});
  assert(!m.lastRenderedActivity);
  assert(!m.launchGrantedReader(false)); expect({"visible", "factory:secret", "fail", "repaint"});
  puts("book_open_feedback routes: PASS");
}
