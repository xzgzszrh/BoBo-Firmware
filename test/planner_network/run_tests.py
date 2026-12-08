"""Host regressions for production Planner/PlannerFeed/NetworkStartup/WeReadJobRunner.

No firmware build or dependency download. Run with Python 3 and CXX (default c++).
The sources are copied unchanged to a temporary tree so only hardware/cloud/UI
headers are stubbed; ArduinoJson is the project's installed real dependency.
BoBoCloud's three tested functions are extracted verbatim (not reimplemented).
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
STUBS = {
    "Arduino.h": '#pragma once\n#include "Runtime.h"\n',
    "WiFi.h": '#pragma once\n#include "Runtime.h"\n',
    "freertos/FreeRTOS.h": '#pragma once\n#include "Runtime.h"\n',
    "freertos/task.h": '#pragma once\n#include "Runtime.h"\n',
    "Logging.h": '#pragma once\n#include "Runtime.h"\n#define LOG_ERR(tag, ...) testLog(__VA_ARGS__)\n#define LOG_INF(tag, ...) testLog(__VA_ARGS__)\n#define LOG_DBG(tag, ...) testLog(__VA_ARGS__)\n',
    "I18n.h": '#pragma once\n#define tr(key) #key\n',
    "WeReadStore.h": '''#pragma once
#include <cstdint>
struct WeReadStore {
  struct ShelfRecord {
    char bookId[64]{}, title[192]{}, author[96]{}, coverUrl[512]{}, category[64]{};
    uint32_t readUpdateTime = 0, bookVersion = 0, progressPerMille = 0, readingTimeSec = 0, lastChapterIdx = 0;
    uint8_t kind = 0, finished = 0, reserved[2]{};
  };
};
static_assert(sizeof(WeReadStore::ShelfRecord) == 952);
''',
    "CrossPointSettings.h": '''#pragma once
struct Settings { static constexpr int WEREAD_NETWORK_ONLINE = 1; int wereadNetworkMode = 0; };
using CrossPointSettings = Settings;
inline Settings settings;
#define SETTINGS settings
''',
    "WifiCredentialStore.h": '''#pragma once
#include <string>
struct Credential { std::string ssid = "saved-test", password = "test-secret"; };
struct CredentialStore {
  Credential credential; bool available = true; int loads = 0;
  void loadFromFile() { ++loads; }
  std::string getLastConnectedSsid() { return credential.ssid; }
  const Credential* findCredential(const std::string&) { return available ? &credential : nullptr; }
  const Credential* getCredentialAt(int) { return available ? &credential : nullptr; }
};
inline CredentialStore credentialStore;
#define WIFI_STORE credentialStore
''',
    "FontCacheManager.h": '#pragma once\nstruct FontCacheManager { void clearCache() {} };\n',
    "GfxRenderer.h": '#pragma once\n#include <FontCacheManager.h>\nstruct GfxRenderer { FontCacheManager* getFontCacheManager() { return nullptr; } };\n',
    "SdCardFontSystem.h": '#pragma once\n',
    "activities/RenderLock.h": '#pragma once\nstruct RenderLock {};\n',
    "esp_heap_caps.h": '''#pragma once
#include <cassert>
#include <cstdlib>
#include <cstdint>
constexpr uint32_t MALLOC_CAP_INTERNAL = 1, MALLOC_CAP_8BIT = 2, MALLOC_CAP_SPIRAM = 4;
inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline void* heap_caps_realloc(void* p, size_t n, uint32_t) { return realloc(p, n); }
inline void heap_caps_free(void* p) { free(p); }
inline size_t heap_caps_get_free_size(uint32_t c) { assert(c == 3); return 110000; }
inline size_t heap_caps_get_largest_free_block(uint32_t c) { assert(c == 3); return 90000; }
inline size_t heap_caps_get_minimum_free_size(uint32_t c) { assert(c == 3); return 2640; }
''',
    "HalStorage.h": '''#pragma once
#include <string>
#include <cstddef>
#include <cstdint>
struct HalFile {
  size_t write(uint8_t) { return 1; }
  size_t write(const uint8_t*, size_t n) { return n; }
};
struct TestStorage {
  bool ensureDirectoryExists(const char*) { return false; }
  bool openFileForWrite(const char*, const std::string&, HalFile&) { return false; }
  bool replaceFile(const char*, const char*) { return false; }
  void remove(const char*) {}
  bool exists(const char*) { return false; }
  bool readFileToString(const char*, const std::string&, size_t, std::string&) { return false; }
};
inline TestStorage Storage;
''',
    "FreeInkApp.h": '''#pragma once
#include <cstdint>
namespace freeink::ui {
struct ListItem {
  const char *label = nullptr, *subtitle = nullptr, *value = nullptr, *sectionHeading = nullptr;
  int16_t actionValue = 0; bool toggle = false, toggleChecked = false;
};
}
''',
    "network/BoBoCloud.h": '''#pragma once
#include <ArduinoJson.h>
#include <atomic>
#include <string>
namespace bobocloud {
struct Status { bool bound = true; };
inline Status status() { return {}; }
int plannerRequest(const char*, const std::string&, const std::string&, JsonDocument&, const std::atomic<bool>* = nullptr);
// Capsule uploads have their own suite (run_upload_tests.py); these suites never start one.
inline int plannerUpload(const char*, const char*, uint64_t, uint32_t, JsonDocument&, const std::atomic<bool>* = nullptr) {
  return -1;
}
}
''',
}


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    cxx = os.environ.get("CXX", "c++")
    if not shutil.which(cxx):
        raise SystemExit(f"Missing host C++ compiler: {cxx}; no tools were installed")
    json = next(iter(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h")), None)
    if not json:
        raise SystemExit("Missing installed ArduinoJson dependency; no dependency was downloaded")
    with tempfile.TemporaryDirectory(prefix="planner-network-") as directory:
        work = Path(directory)
        shutil.copytree(json.parent, work / "ArduinoJson")
        for name, text in STUBS.items():
            path = work / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
        shutil.copyfile(HERE / "Runtime.h", work / "Runtime.h")
        shutil.copyfile(HERE / "WeReadClientStub.h", work / "WeReadClient.h")
        shutil.copyfile(ROOT / "lib/Memory/Memory.h", work / "Memory.h")
        shutil.copyfile(ROOT / "lib/hal/SdPaths.h", work / "SdPaths.h")
        sources = ["NetworkStartup.cpp", "NetworkStartup.h", "planner/Planner.cpp", "planner/Planner.h",
                   "activities/planner/PlannerFeed.cpp", "activities/planner/PlannerFeed.h", "util/PsramJson.h",
                   "activities/weread/WeReadJobRunner.cpp", "activities/weread/WeReadJobRunner.h"]
        for name in sources:
            path = work / name
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / "src" / name, path)
        cloud = (ROOT / "src/network/BoBoCloud.cpp").read_text(encoding="utf-8")
        (work / "CloudFunctions.inc").write_text("\n\n".join(function(cloud, s) for s in (
            "bool lockWithin(", "void worker(", "int plannerRequest(")), encoding="utf-8")
        common = [cxx, "-std=c++20", "-fno-exceptions", "-fno-rtti", "-pthread", "-Wall", "-Wextra", "-Werror",
                  "-Wno-unused-variable", "-DSIMULATOR", f"-I{work}", f"-I{work / 'ArduinoJson'}"]
        cases = {
            "wifi": ["connecting", "retry", "disconnect", "manual", "ap", "failure", "shutdown", "leases", "wrap"],
            "planner": ["admission", "feeds", "dedup", "release", "cancel", "busy", "rollback", "stress"],
            "cloud": ["backoff", "cancel", "request", "post-401", "get-401"],
            "weread": ["lease", "cancel", "cancel-before-run", "begin-failure", "create-failure",
                       "allocation-failure", "restart-stress", "fifo-full-and-copy", "concurrent-admission", "diagnostics",
                       "cancel-at-complete"],
        }
        for suite, scenarios in cases.items():
            extra = [str(work / "NetworkStartup.cpp")]
            if suite == "planner":
                extra += [str(work / "planner/Planner.cpp"), str(work / "activities/planner/PlannerFeed.cpp")]
            elif suite == "weread":
                extra += [str(work / "planner/Planner.cpp"), str(work / "activities/weread/WeReadJobRunner.cpp")]
            exe = work / f"{suite}-test"
            subprocess.run(common + extra + [str(HERE / f"check_{suite}.cpp"), "-o", str(exe)], check=True)
            for case in scenarios:
                subprocess.run([str(exe), case], check=True, timeout=15)
                print(f"PASS {suite}/{case}", flush=True)
        # Integration contracts: activity lifecycle calls and all station joins use the controller.
        # 事项 (Braun v2): the day and month views come through the shared worker with their SD
        # caches; the planner day is read from the Today cache; every feed is released on exit.
        tasks = (ROOT / "src/activities/home/TasksActivity.cpp").read_text(encoding="utf-8")
        assert 'dayFeed_.load("calendar?day=" + key, ("cal-day-" + key).c_str())' in tasks
        assert 'monthFeeds_[slot].load(path, ("cal-month-" + key).c_str())' in tasks
        assert "planner::loadCache(planner::kTodayCache, doc)" in tasks
        on_exit = function(tasks, "void TasksActivity::onExit()")
        assert "dayFeed_.release(renderer)" in on_exit and "feed.release(renderer)" in on_exit
        home = (ROOT / "src/activities/home/HomeActivity.cpp").read_text(encoding="utf-8")
        assert "job_.reset()" in function(home, "void HomeActivity::onExit()")
        assert "refreshPending_ = false" in function(home, "void HomeActivity::onExit()")
        assert "lastAdmission_ >= 1000" in function(home, "void HomeActivity::pumpJob()")
        for path in (ROOT / "src").rglob("*.cpp"):
            if path.name != "NetworkStartup.cpp":
                assert not any("WiFi.begin(" in line and not line.lstrip().startswith("//")
                               for line in path.read_text(encoding="utf-8").splitlines()), path
        print("PASS integration/lifecycle-and-single-wifi-entry", flush=True)
    count = sum(len(scenarios) for scenarios in cases.values()) + 1
    import run_upload_tests  # capsule uploads: same shared stubs, its own SD card and HTTPS stand-ins
    count += run_upload_tests.run(cxx, STUBS, function)
    print(f"{count} scenarios passed; production C++ compiled with no exceptions/RTTI", flush=True)


if __name__ == "__main__":
    main()
