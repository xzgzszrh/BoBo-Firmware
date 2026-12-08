#!/usr/bin/env python3
"""Host regressions for the Braun v2 Today and 事项 pages: python3 test/today_ui/run_tests.py [preview-dir]

For just the Today page's four lower modules, run with --lower-panels [preview-dir]. It renders each
panel without a footer to mask overflow and checks pixels, action targets and the schedule
baseline on both boards; it does not compile the Tasks page. Point ARDUINOJSON_INCLUDE
at an existing ArduinoJson src directory if this checkout has no .pio/libdeps cache.

Compiles the production page code unchanged -- components/TodayHomeUi, PlannerUi,
TimeGridUi, UiChrome, the real MainTabBarHelper tab bar, activities/home/TasksActivity
and planner/{Agenda,Calendar,TodayFocus} -- with parseRow/parseToday extracted verbatim
from planner/Planner.cpp, the real lib/I18n strings, and the production renderer
primitives (lib/GfxRenderer, as test/gfx_primitives does) drawing into a host panel
with the board's built-in fonts (lib/EpdFont/builtinFonts, inflated with lib/uzlib).
Doubles stand in for the activity framework, input, storage and the theme header.
Builds and runs once per board (S3 480x800, Plus 684x1216):

  time-grid      方格时钟 geometry (spec 3), 96/24-slot heat, clock and stale snapshots, cell pixels
  wrapping       CJK-aware wrapping (plannerui::wrapLines) with the real font metrics
  today-layouts  every focus mode and state, worst-case titles: nothing below the content
                 bottom or in the margins, the lower half fixed, targets, clock-band ticks
  today-rows     under the grid when the focus slot holds the day: BoBo's jobs (jobRows) as
                 rows, else tomorrow, else a quiet line; 今天没有安排 only on a free day
  tasks-layouts  事项 日 (paged) and 月 (5 and 6 weeks) within the page, the 以后 row, proposals
                 answered by their pills only
  avatar         the default avatar is 1 bit: outlines, symmetric, no filled disc

With a preview dir it also writes today-*.png / tasks-*.png per board. Uses an existing
C++20 compiler (native g++/clang++, or WSL Ubuntu from Windows); nothing is installed.
"""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent

SCENARIOS = ["time-grid", "wrapping", "today-layouts", "today-rows", "lower-panels", "tasks-layouts", "avatar"]


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def braun_metrics():
    theme = (ROOT / "src/components/themes/braun/BraunTheme.h").read_text(encoding="utf-8")
    match = re.search(r"namespace BraunMetrics \{\n(.*?)\n\}  // namespace BraunMetrics", theme, re.S)
    assert match, "BraunMetrics::values not found"
    return match.group(1)


STUBS = {
    "Arduino.h": """#pragma once
#include <cstdint>
inline uint32_t testMillis = 1000;
inline uint32_t millis() { return testMillis; }
inline uint32_t micros() { return testMillis * 1000; }
""",
    "BoardConfig.h": """#pragma once
struct BoardConfig {
  static bool hasTouch() { return true; }
};
""",
    "HalDisplay.h": """#pragma once
#include <cstdint>
class HalDisplay {
 public:
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
  enum class GrayscaleMode { Overlay, Direct, Absolute };
  struct GrayscaleCapabilities {};
  static constexpr uint16_t DISPLAY_WIDTH = 800;
  static constexpr uint16_t DISPLAY_HEIGHT = 480;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;
  void drawImage(const uint8_t*, uint16_t, uint16_t, uint16_t, uint16_t) {}
};
""",
    "Logging.h": """#pragma once
#define LOG_ERR(...) ((void)0)
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
""",
    "HalStorage.h": """#pragma once
#include <cstddef>
#include <string>
// No card: nothing exists, directories list empty, removals are counted.
struct HalFile {
  explicit operator bool() const { return false; }
  bool isDirectory() const { return false; }
  HalFile openNextFile() { return {}; }
  size_t getName(char*, size_t) { return 0; }
};
struct TestStorage {
  int removed = 0;
  bool exists(const char*) { return false; }
  bool openFileForRead(const char*, const std::string&, HalFile&) { return false; }
  HalFile open(const char*) { return {}; }
  bool remove(const char*) { return ++removed, true; }
};
inline TestStorage Storage;
""",
    "network/BoBoCloud.h": """#pragma once
// Signed out, no avatar picture: the default avatar is drawn.
namespace bobocloud {
struct Status {
  bool bound = false;
};
inline Status status() { return {}; }
inline constexpr const char* kAvatarCacheKey = "bobo-avatar";
}  // namespace bobocloud
""",
    "esp_heap_caps.h": """#pragma once
#include <cstdint>
#include <cstdlib>
constexpr uint32_t MALLOC_CAP_INTERNAL = 1, MALLOC_CAP_8BIT = 2, MALLOC_CAP_SPIRAM = 4;
inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline void* heap_caps_realloc(void* p, size_t n, uint32_t) { return realloc(p, n); }
inline void heap_caps_free(void* p) { free(p); }
""",
    "WeReadStore.h": """#pragma once
#include <string>
struct WeReadStore {
  static std::string bookDirectory(const char* id) { return std::string("/.bobo/weread/") + id; }
};
""",
    "activities/weread/WeReadCoverUi.h": """#pragma once
#include <GfxRenderer.h>
#include <string>
#include "components/themes/BaseTheme.h"
#include "fontIds.h"
// No cover renders on the host: the placeholder card (a dark card with the title).
namespace WeReadCoverUi {
inline std::string largeCoverPath(const std::string& dir, int, int) { return dir + "/cover.card.bmp"; }
inline bool drawCachedCover(const GfxRenderer&, const std::string&, const Rect&) { return false; }
inline void drawCoverPlaceholderCard(const GfxRenderer& r, const std::string& title, const Rect& rect) {
  r.fillRect(rect.x, rect.y, rect.width, rect.height, true);
  r.drawRect(rect.x + 10, rect.y + 12, rect.width - 20, rect.height - 24, false);
  int y = rect.y + rect.height / 5;
  for (const auto& line : r.wrappedText(UI_12_FONT_ID, title.c_str(), rect.width - 36, 3)) {
    const int w = r.getTextWidth(UI_12_FONT_ID, line.c_str());
    r.drawText(UI_12_FONT_ID, rect.x + (rect.width - w) / 2, y, line.c_str(), false);
    y += r.getLineHeight(UI_12_FONT_ID);
  }
}
}  // namespace WeReadCoverUi
""",
    "components/UITheme.h": """#pragma once
#include <GfxRenderer.h>
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"
#include "fontIds.h"
#include "components/ButtonDevice.h"
// The Braun metrics, verbatim from components/themes/braun/BraunTheme.h.
namespace BraunMetrics {
@BRAUN@
}  // namespace BraunMetrics
// Header double: BraunTheme's status strip (clock left, battery right) and, for a
// titled band, the title and the closing hairline.
struct HostTheme {
  void drawHeader(const GfxRenderer& r, const Rect rect, const char* title, const char* = nullptr,
                  bool = true) const {
    const ThemeMetrics& m = BraunMetrics::values;
    const int smallH = r.getLineHeight(SMALL_FONT_ID);
    r.drawText(SMALL_FONT_ID, m.contentSidePadding, rect.y + (m.batteryBarHeight - smallH) / 2, "15:20");
    const int bw = ui::pick(24, 30), bh = ui::pick(13, 16);
    const int bx = rect.x + rect.width - m.contentSidePadding - bw - 2, by = rect.y + (m.batteryBarHeight - bh) / 2;
    r.drawRoundedRect(bx, by, bw, bh, 2, 3, true);
    r.fillRect(bx + 4, by + 4, bw * 6 / 10, bh - 8, true);
    r.fillRect(bx + bw, by + bh / 3, 2, bh / 3, true);
    if (!title || rect.height < m.headerHeight) return;
    const int titleH = r.getLineHeight(UI_12_FONT_ID);
    r.drawText(UI_12_FONT_ID, m.headerSidePadding, rect.y + rect.height - ui::pick(11, 13) - titleH, title);
    ui::chrome::rule(r, rect.x + m.headerSidePadding,
                     rect.y + rect.height - ui::chrome::kHairline - ui::chrome::kGrid / 4,
                     rect.width - m.headerSidePadding * 2);
  }
  void drawButtonHints(GfxRenderer&, const char*, const char*, const char*, const char*) const {}
};
class UITheme {
 public:
  static UITheme& getInstance() {
    static UITheme instance;
    return instance;
  }
  const ThemeMetrics& getMetrics() const { return BraunMetrics::values; }
  const HostTheme& getTheme() const { return theme; }
 private:
  HostTheme theme;
};
#define GUI UITheme::getInstance().getTheme()
""",
    "MappedInputManager.h": """#pragma once
// Input double: one queued tap or button release at a time.
class MappedInputManager {
 public:
  enum class Button { Back, Confirm, Left, Right, Up, Down, Power, PageBack, PageForward, NavNext, NavPrevious,
                      ScreenLeft, ScreenRight, ScreenUp, ScreenDown };
  enum class SwipeDir { None, Left, Right, Up, Down };
  struct Labels { const char *btn1, *btn2, *btn3, *btn4; };
  void queueTap(int x, int y) { tap_ = true, x_ = x, y_ = y; }
  void queueButton(Button b) { button_ = b, hasButton_ = true; }
  bool wasScreenTapped(int& x, int& y) const {
    if (!tap_) return false;
    tap_ = false;
    x = x_, y = y_;
    return true;
  }
  bool wasReleased(Button b, bool = true) const {
    if (!hasButton_ || button_ != b) return false;
    hasButton_ = false;
    return true;
  }
  bool wasPressed(Button, bool = true) const { return false; }
  bool wasLongPressed(Button, unsigned long) const { return false; }
  bool wasScreenLongPress(int&, int&) const { return false; }
  SwipeDir wasSwipe() const { return SwipeDir::None; }
  bool wasBackGesture() const { return false; }
  bool hasTouch() const { return true; }
  Labels mapLabels(const char* a, const char* b, const char* c, const char* d) const { return {a, b, c, d}; }
 private:
  mutable bool tap_ = false, hasButton_ = false;
  int x_ = 0, y_ = 0;
  Button button_ = Button::Back;
};
""",
    "activities/ActivityManager.h": """#pragma once
#include "activities/MainTab.h"
class Activity;
struct ActivityManager {
  MainTab lastTab = MainTab::None;
  void goToMainTab(MainTab tab) { lastTab = tab; }
  void goHome() {}
  bool retainsFrameFor(const Activity*) const { return true; }
};
inline ActivityManager activityManager;
""",
    "activities/Activity.h": """#pragma once
#include <GfxRenderer.h>
#include <functional>
#include <memory>
#include <string>
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/MainTab.h"
struct RenderLock {
  RenderLock() {}
  ~RenderLock() {}
};
struct ActivityResult {
  bool isCancelled = false;
};
using ActivityResultHandler = std::function<void(const ActivityResult&)>;
class Activity {
 protected:
  std::string name;
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
 public:
  Activity(std::string n, GfxRenderer& r, MappedInputManager& m) : name(std::move(n)), renderer(r), mappedInput(m) {}
  virtual ~Activity() = default;
  virtual void onEnter() {}
  virtual void onExit() {}
  virtual void loop() {}
  virtual void render(RenderLock&&) {}
  virtual MainTab mainTab() const { return MainTab::None; }
  virtual void requestUpdate(bool = false) { ++updates; }
  void startActivityForResult(std::unique_ptr<Activity>&&, ActivityResultHandler) { ++started; }
  int updates = 0, started = 0;
};
""",
    "activities/planner/PlannerItemActivity.h": """#pragma once
#include <string>
#include "activities/Activity.h"
class PlannerItemActivity : public Activity {
 public:
  PlannerItemActivity(GfxRenderer& r, MappedInputManager& m, std::string id)
      : Activity("PlannerItem", r, m), id(std::move(id)) {}
  std::string id;
};
""",
    "activities/home/LaterItemsActivity.h": """#pragma once
#include "activities/Activity.h"
class LaterItemsActivity : public Activity {
 public:
  LaterItemsActivity(GfxRenderer& r, MappedInputManager& m) : Activity("LaterItems", r, m) {}
};
""",
    "activities/planner/PlannerFeed.h": """#pragma once
#include <ArduinoJson.h>
#include <map>
#include <string>
#include <vector>
#include "planner/Planner.h"
class GfxRenderer;
// Feed double: GET responses come from `feeds` (path -> JSON), posts are recorded.
extern std::map<std::string, std::string> feeds;
class PlannerFeed {
 public:
  enum class State : uint8_t { Idle, Loading, Ready, Failed };
  void load(std::string path, const char* = nullptr) {
    path_ = std::move(path);
    const auto it = feeds.find(path_);
    hasData_ = it != feeds.end() && !deserializeJson(doc_, it->second);
    state_ = hasData_ ? State::Ready : State::Failed;
    error_ = hasData_ ? "" : "offline";
  }
  bool post(const std::string& path, const std::string& body) {
    posts.push_back(path + " " + body);
    return true;
  }
  bool poll() { return false; }
  bool pollAction(bool&, std::string&) { return false; }
  bool busy() const { return false; }
  void release(GfxRenderer&) {}
  JsonVariantConst data() const { return doc_.as<JsonVariantConst>(); }
  bool hasData() const { return hasData_; }
  State state() const { return state_; }
  const std::string& error() const { return error_; }
  const std::string& path() const { return path_; }
  std::vector<std::string> posts;
 private:
  JsonDocument doc_;
  std::string path_, error_;
  State state_ = State::Idle;
  bool hasData_ = false;
};
""",
    "components/OptionPopup.h": """#pragma once
#include <I18n.h>
#include <functional>
#include "GfxRenderer.h"
#include "MappedInputManager.h"
class OptionPopup {
 public:
  void show(StrId, const StrId*, int, int, std::function<void(int)>) { active_ = true; }
  void showMessage(const char*, const char*, const char* const*, int, int, std::function<void(int)>) {
    active_ = true;
  }
  bool handleInput(MappedInputManager&, const std::function<void()>&) {
    active_ = false;
    return true;
  }
  bool processRender(GfxRenderer&, const MappedInputManager&) const { return false; }
  bool isActive() const { return active_; }
  void dismiss() { active_ = false; }
 private:
  bool active_ = false;
};
""",
    "util/ButtonNavigator.h": """#pragma once
#include <functional>
class ButtonNavigator {
 public:
  using Callback = std::function<void()>;
  void onNext(const Callback&) {}
  void onPrevious(const Callback&) {}
};
""",
    "HapticFeedback.h": """#pragma once
namespace haptic_feedback {
inline void touchAction(bool = false) {}
}
""",
    "CrossPointSettings.h": """#pragma once
#include <cstdint>
class CrossPointSettings {
 public:
  enum TODAY_FOCUS { TODAY_FOCUS_AUTO = 0, TODAY_FOCUS_READING = 1, TODAY_FOCUS_TASK = 2, TODAY_FOCUS_BRIEF = 3,
                     TODAY_FOCUS_COUNT };
  static constexpr uint8_t TODAY_LOWER_SCHEDULE = 0, TODAY_LOWER_APPS = 1, TODAY_LOWER_READING = 2,
                           TODAY_LOWER_POMODORO = 3, TODAY_LOWER_COUNT = 4;
  uint8_t todayFocus = TODAY_FOCUS_AUTO;
  bool saveToFile() { return true; }
};
inline CrossPointSettings hostSettings;
#define SETTINGS hostSettings
""",
    "CrossPointState.h": """#pragma once
#include <cstdint>
struct CrossPointState {
  uint32_t lastReadAt = 0;
  bool saveToFile() { return true; }
};
inline CrossPointState hostState;
#define APP_STATE hostState
""",
}

GFX_STUBS = {
    "Bitmap.h": """#pragma once
#include "HalStorage.h"
enum class BmpReaderError { Ok, Unsupported };
class Bitmap {
 public:
  explicit Bitmap(HalFile&) {}
  BmpReaderError parseHeaders() { return BmpReaderError::Unsupported; }
  int getWidth() const { return 0; }
  int getHeight() const { return 0; }
};
""",
    "FontCacheManager.h": """#pragma once
class FontCacheManager {
 public:
  bool isScanning() const { return false; }
};
""",
}

PLANNER_PARSE = [
    "std::string text(JsonVariantConst v)",
    "Origin origin(const char* value)",
    "void parseHeat(JsonVariantConst v, Heat& out)",
    "void parseBrief(JsonVariantConst v, Brief& out)",
    "void parseNextEvent(JsonVariantConst v, NextEvent& out)",
]

# Page code under test: compiled with -Werror.
PAGE_SOURCES = [
    "src/components/TodayHomeUi.cpp", "src/components/PlannerUi.cpp", "src/components/TimeGridUi.cpp",
    "src/activities/home/TasksActivity.cpp", "src/planner/Agenda.cpp", "src/planner/Calendar.cpp",
    "src/components/AvatarUi.cpp", "src/components/BraunKeys.cpp",
]
OTHER_SOURCES = [
    "src/components/UiChrome.cpp", "src/planner/TodayFocus.cpp", "lib/EpdFont/EpdFont.cpp",
    "lib/EpdFont/EpdFontFamily.cpp", "lib/Utf8/Utf8.cpp", "lib/I18n/I18n.cpp", "lib/I18n/I18nStrings.cpp",
]


def toolchain():
    for name in (os.environ.get("CXX"), "g++", "clang++"):
        if name and shutil.which(shlex.split(name)[0]):
            cc = "gcc" if shutil.which("gcc") else "cc"
            return shlex.split(name), [cc], [], str
    if os.name == "nt" and shutil.which("wsl"):
        prefix = ["wsl", "-d", "Ubuntu", "--exec"]

        def to_wsl(path):
            return subprocess.check_output(prefix + ["wslpath", "-u", str(path)], text=True).strip()

        return ["g++"], ["gcc"], prefix, to_wsl
    raise SystemExit("C++20 compiler unavailable; use native g++/clang++ or the existing WSL Ubuntu")


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def prepare(work):
    stubs = work / "stubs"
    for name, text in STUBS.items():
        write(stubs / name, text.replace("@BRAUN@", braun_metrics()))
    gfx = work / "gfx"
    gfx.mkdir()
    for name in ("GfxRenderer.h", "GfxRendererInternal.h", "GfxRendererPrimitives.cpp"):
        shutil.copyfile(ROOT / "lib/GfxRenderer" / name, gfx / name)
    for name, text in GFX_STUBS.items():
        write(gfx / name, text)
    (work / "Memory").mkdir()
    shutil.copyfile(ROOT / "lib/Memory/Memory.h", work / "Memory/Memory.h")
    renderer = (ROOT / "lib/GfxRenderer/GfxRenderer.cpp").read_text(encoding="utf-8")
    write(gfx / "ScreenSize.inc", "".join(function(renderer, s) for s in (
        "int GfxRenderer::getScreenWidth() const", "int GfxRenderer::getScreenHeight() const")))
    text = (ROOT / "lib/GfxRenderer/GfxRendererText.cpp").read_text(encoding="utf-8")
    write(gfx / "TextLayout.inc", "".join(function(text, s) for s in (
        "std::string GfxRenderer::truncatedText(", "std::vector<std::string> GfxRenderer::wrappedText(")))
    planner = (ROOT / "src/planner/Planner.cpp").read_text(encoding="utf-8")
    write(work / "PlannerParse.cpp",
          "// parseRow / parseToday and their helpers, verbatim from src/planner/Planner.cpp.\n"
          "#include \"planner/Planner.h\"\n#include <algorithm>\n#include <cstring>\n#include <new>\n"
          "namespace planner {\nnamespace {\n" + "".join(function(planner, s) for s in PLANNER_PARSE) +
          "}  // namespace\n" + function(planner, "void parseRow(JsonVariantConst v, Row& out)") +
          function(planner, "bool parseToday(JsonVariantConst v, Today& out)") + "}  // namespace planner\n")


def build(work, large, cxx, cc, prefix, target, lower_only=False):
    json = next(iter(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h")), None)
    if os.environ.get("ARDUINOJSON_INCLUDE"):
        json = Path(os.environ["ARDUINOJSON_INCLUDE"]).resolve() / "ArduinoJson.h"
    if not json or not json.is_file():
        raise SystemExit("Missing installed ArduinoJson dependency; no dependency was downloaded")
    includes = []
    for path in (work / "stubs", work, work / "i18n", work / "gfx", ROOT / "lib/GfxRenderer", HERE, ROOT / "src",
                 ROOT / "lib/I18n", ROOT / "lib/EpdFont", ROOT / "lib/Utf8", ROOT / "lib/uzlib/src", work / "Memory", json.parent, ROOT / "lib/hal",
                 ROOT / "freeink-sdk/libs/assets/Icons/include", ROOT / "lib/bobo-hal/include", ROOT / "lib/bobo-hal/host"):
        includes += ["-I", target(path)]
    define = f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}"
    out = work / f"obj-{large}"
    out.mkdir()
    base = ["-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", define, "-DSIMULATOR"] + includes
    lax = ["-w"]
    strict = ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-missing-field-initializers"]
    jobs = []
    objects = []

    def compile_one(compiler, flags, source, name):
        obj = out / (name + ".o")
        objects.append(obj)
        jobs.append(subprocess.Popen(prefix + compiler + flags + ["-c", target(source), "-o", target(obj)], cwd=ROOT))

    compile_one(cc, ["-O1", "-w", "-I", target(ROOT / "lib/uzlib/src")], ROOT / "lib/uzlib/src/tinflate.c", "tinflate")
    for i, source in enumerate(PAGE_SOURCES):
        if lower_only and source == "src/activities/home/TasksActivity.cpp":
            continue
        compile_one(cxx, base + strict, ROOT / source, f"page{i}")
    for i, source in enumerate(OTHER_SOURCES):
        path = ROOT / source
        if source.endswith("I18nStrings.cpp") and not path.exists():
            path = work / "i18n/I18nStrings.cpp"
        compile_one(cxx, base + lax, path, f"lib{i}")
    compile_one(cxx, base + lax, work / "PlannerParse.cpp", "parse")
    compile_one(cxx, base + lax, HERE / "HostRenderer.cpp", "host")
    compile_one(cxx, base + strict + (["-DTODAY_LOWER_STANDALONE"] if lower_only else []),
                HERE / "lower_panels.cpp", "lower-panels")
    if not lower_only:
        compile_one(cxx, base + strict + ["-Wno-unused-function"], HERE / "ui_test.cpp", "test")
    failed = [job.args for job in jobs if job.wait() != 0]
    if failed:
        raise SystemExit(f"{len(failed)} compile step(s) failed")
    binary = work / f"ui-test-{large}"
    subprocess.run(prefix + cxx + [target(o) for o in objects] + ["-o", target(binary)], check=True, cwd=ROOT)
    return binary


def prepare_assets(work):
    if not (ROOT / "lib/I18n/I18nStrings.cpp").exists():
        (work / "i18n").mkdir()
        subprocess.run([sys.executable, str(ROOT / "scripts/gen_i18n.py"), str(ROOT / "lib/I18n/translations"),
                        str(work / "i18n")], check=True, stdout=subprocess.DEVNULL)
    # The host renderer still uses the pre-TTF bitmap faces. Restore only into the temporary include tree.
    for size in (8, 10, 12, 15):
        name = f"builtinFonts/bobo_ui_{size}.h"
        if not (ROOT / "lib/EpdFont" / name).exists():
            out = work / name
            out.parent.mkdir(exist_ok=True)
            with out.open("wb") as face:
                subprocess.run(["git", "show", f"3efb600a^:lib/EpdFont/{name}"], cwd=ROOT, stdout=face, check=True)


def main():
    args = sys.argv[1:]
    lower_only = args[:1] == ["--lower-panels"]
    if lower_only:
        args = args[1:]
    preview = Path(args[0]).resolve() if args else None
    cxx, cc, prefix, target = toolchain()
    with tempfile.TemporaryDirectory(prefix=".today-ui-", dir=HERE) as directory:
        work = Path(directory)
        prepare(work)
        prepare_assets(work)
        for large, board in ((0, "s3"), (1, "plus")):
            binary = build(work, large, cxx, cc, prefix, target, lower_only)
            if lower_only:
                subprocess.run(prefix + [target(binary)], check=True, cwd=ROOT)
                print(f"PASS today-ui/{board}/lower-panels", flush=True)
                if preview:
                    folder = preview / board
                    folder.mkdir(parents=True, exist_ok=True)
                    subprocess.run(prefix + [target(binary), target(folder)], check=True, cwd=ROOT)
                continue
            for case in SCENARIOS:
                subprocess.run(prefix + [target(binary), case], check=True, cwd=ROOT, timeout=300)
                print(f"PASS today-ui/{board}/{case}", flush=True)
            if preview:
                folder = preview / board
                folder.mkdir(parents=True, exist_ok=True)
                subprocess.run(prefix + [target(binary), "previews", target(folder)], check=True, cwd=ROOT, timeout=300)
                print(f"previews: {folder}", flush=True)
    if lower_only:
        return
    print(f"{len(SCENARIOS) * 2} Today/事项 v2 page scenarios passed on both boards", flush=True)


if __name__ == "__main__":
    main()
