"""Host regressions for the Today v2 logic layer: python3 test/planner_today/run_tests.py

Compiles the production planner/Planner.cpp (parseToday/parseRow: brief, nextEvent,
capsules, focusStats, focus.startedAt, row origin, the 24- and 96-slot heat),
planner/TodayFocus.cpp (focus slot auto order, reading clock), CrossPointSettings.cpp
(SETTINGS.todayFocus) and CrossPointState.cpp (lastReadAt) unchanged, with the
planner_network stubs for hardware/cloud headers plus a few for the settings
dependencies. ArduinoJson is the project's installed dependency. No firmware build,
device or network; nothing is installed.
"""
from pathlib import Path
import importlib.util
import os
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
# Shared hardware/cloud stubs and the function extractor of the planner network suite.
_spec = importlib.util.spec_from_file_location("planner_network_tests", HERE.parent / "planner_network/run_tests.py")
planner_network = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(planner_network)

SCENARIOS = ["parse-legacy", "parse-v2", "parse-heat", "parse-optional", "focus-order", "focus-signals",
             "focus-clock", "settings", "state", "row-fields", "glyph-kind", "agenda-order", "dates",
             "calendar-month", "calendar-day", "today-jobs", "today-job-rows", "today-open", "today-asks",
             "cache-prune"]

STUBS = {
    # The real settings header replaces planner_network's stand-in; these cover its sources' includes.
    "I18nKeys.h": """#pragma once
#include <cstdint>
enum class Language : uint8_t { EN = 0, ZH_CN = 1 };
enum class StrId : uint16_t { STR_NONE };
""",
    "I18n.h": """#pragma once
#include <cstdint>
#include <cstring>
#include "I18nKeys.h"
#define tr(key) #key
inline constexpr const char* LANGUAGE_CODES[] = {"EN", "ZH_CN"};
inline uint8_t getLanguageCount() { return 2; }
struct I18n {
  static Language languageFromCode(const char* code) { return std::strcmp(code, "EN") == 0 ? Language::EN : Language::ZH_CN; }
};
""",
    "ObfuscationUtils.h": """#pragma once
#include <cstddef>
#include <string>
namespace obfuscation {
inline std::string obfuscateToBase64(const char* text) { return text; }
inline std::string deobfuscateFromBase64(const char* text, size_t, bool* ok, bool* tooLong) {
  *ok = true;
  *tooLong = false;
  return text;
}
}
""",
    "SupportEvents.h": """#pragma once
namespace support {
enum class Event { SkillKeyInvalid, SkillKeyLoaded, SkillKeyMissing };
inline void record(Event) {}
}
""",
    "ReaderFontSizes.h": """#pragma once
#include <cstddef>
#include <cstdint>
inline constexpr uint8_t VECTOR_READER_POINT_SIZES[] = {8, 10, 12, 14, 16, 18, 20, 22};
inline uint8_t snapToNearestPointSize(const uint8_t*, size_t, uint8_t pt) { return pt; }
""",
    "fontIds.h": "#pragma once\ninline constexpr int CJK_UI_12_FONT_ID = 12;\n",
    "SettingsList.h": """#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include "CrossPointSettings.h"
struct BoardConfig {
  static bool hasHomeKey() { return false; }
};
enum class SettingType { TOGGLE, ENUM, VALUE };
// The generic settings loop sees no entries: todayFocus is persisted by hand.
struct SettingInfo {
  const char* key = nullptr;
  uint8_t CrossPointSettings::* valuePtr = nullptr;
  size_t stringOffset = 0, stringMaxLen = 0;
  bool obfuscated = false;
  SettingType type = SettingType::TOGGLE;
  struct Range { uint8_t min = 0, max = 0; } valueRange;
  std::vector<int> enumLabels() const { return {}; }
};
inline std::vector<SettingInfo> getSettingsList() { return {}; }
namespace home_button {
inline constexpr uint8_t CrossPointSettings::* FIELDS[] = {&CrossPointSettings::homeButtonTapAction,
                                                           &CrossPointSettings::homeButtonDoubleTapAction,
                                                           &CrossPointSettings::homeButtonLongPressAction};
inline constexpr const char* KEYS[] = {"homeButtonTapAction", "homeButtonDoubleTapAction", "homeButtonLongPressAction"};
}
""",
}

SOURCES = {
    "src/planner/Planner.cpp": "planner/Planner.cpp", "src/planner/Planner.h": "planner/Planner.h",
    "src/planner/TodayFocus.cpp": "planner/TodayFocus.cpp", "src/planner/TodayFocus.h": "planner/TodayFocus.h",
    "src/planner/Agenda.cpp": "planner/Agenda.cpp", "src/planner/Agenda.h": "planner/Agenda.h",
    "src/planner/Calendar.cpp": "planner/Calendar.cpp", "src/planner/Calendar.h": "planner/Calendar.h",
    "src/NetworkStartup.cpp": "NetworkStartup.cpp", "src/NetworkStartup.h": "NetworkStartup.h",
    "src/util/PsramJson.h": "util/PsramJson.h", "src/util/TimeUtils.h": "util/TimeUtils.h",
    "src/util/HomeButtonInput.h": "util/HomeButtonInput.h",
    "src/util/ParagraphIndentMigration.h": "util/ParagraphIndentMigration.h",
    "src/CrossPointSettings.cpp": "CrossPointSettings.cpp", "src/CrossPointSettings.h": "CrossPointSettings.h",
    "src/CrossPointState.cpp": "CrossPointState.cpp", "src/CrossPointState.h": "CrossPointState.h",
    "lib/Serialization/PersistableStore.h": "PersistableStore.h",
    "lib/Epub/Epub/ReaderRenderSpec.h": "Epub/ReaderRenderSpec.h",
    "lib/Memory/Memory.h": "Memory.h",
    "lib/hal/SdPaths.h": "SdPaths.h",
}


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def contracts():
    """Source-level wiring the unit tests cannot see."""
    reader = (ROOT / "src/activities/reader/ReaderActivity.cpp").read_text(encoding="utf-8")
    on_exit = planner_network.function(reader, "void ReaderActivity::onExit()")
    note, save = on_exit.find("todayfocus::noteReadingEnded();"), on_exit.rfind("APP_STATE.saveToFile();")
    assert 0 <= note < save, "the reader stamps lastReadAt before it saves APP_STATE"
    focus = (ROOT / "src/planner/TodayFocus.cpp").read_text(encoding="utf-8")
    # The reading clock is SD state (APP_STATE JSON), never an NVS write.
    assert not re.search(r"\b(nvs_|Preferences|bobo::storage::kv|trustedtime::note)", focus)
    print("PASS contracts/reader-stamps-before-save-no-nvs", flush=True)
    # A Today is ~1 KB: never a stack local on the main loop (Today page, sleep screen).
    home = (ROOT / "src/activities/home/HomeActivity.cpp").read_text(encoding="utf-8")
    sleep = (ROOT / "src/activities/boot_sleep/SleepActivity.cpp").read_text(encoding="utf-8")
    for name, text in (("HomeActivity", home), ("SleepActivity", sleep)):
        assert not re.search(r"\bplanner::Today\s+\w+\s*;", text), f"{name} keeps a planner::Today on the stack"
    planner = (ROOT / "src/planner/Planner.cpp").read_text(encoding="utf-8")
    assert not re.search(r"^\s*out = Today\{\};", planner, re.M), "parseToday resets in place, no stack temporary"
    # The Today footer opens 胶囊仓 by its registered app id; item actions use the cloud's op names.
    registry = (ROOT / "src/apps/AppRegistry.cpp").read_text(encoding="utf-8")
    assert '{"capsules", Builtin::Capsules}' in registry and 'openApp("capsules")' in home
    assert 'openApp("inbox")' not in home
    for op in ("doing", "done", "putDown"):
        assert f'"{op}")' in home, f"Today posts op {op}"
    # BoBo's proposals are answered in 事项 only (its pills), never from Today.
    assert '"accept")' not in home and '"dismiss")' not in home
    tasks = (ROOT / "src/activities/home/TasksActivity.cpp").read_text(encoding="utf-8")
    assert 'act(*row, "accept")' in tasks and 'act(*row, "dismiss")' in tasks
    print("PASS contracts/today-off-stack-capsules-ops", flush=True)


def main():
    cxx = os.environ.get("CXX", "c++")
    if not shutil.which(cxx):
        raise SystemExit(f"Missing host C++ compiler: {cxx}; no tools were installed")
    json = next(iter(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h")), None)
    if not json:
        raise SystemExit("Missing installed ArduinoJson dependency; no dependency was downloaded")
    with tempfile.TemporaryDirectory(prefix="planner-today-") as directory:
        work = Path(directory)
        shutil.copytree(json.parent, work / "ArduinoJson")
        for name, text in planner_network.STUBS.items():
            if name not in ("CrossPointSettings.h", "I18n.h"):
                write(work / name, text)
        for name, text in STUBS.items():
            write(work / name, text)
        shutil.copyfile(HERE.parent / "planner_network/Runtime.h", work / "Runtime.h")
        for source, target in SOURCES.items():
            (work / target).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / source, work / target)
        exe = work / "today-test"
        subprocess.run([cxx, "-std=c++20", "-fno-exceptions", "-fno-rtti", "-pthread", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-variable", "-DSIMULATOR", f"-I{work}", f"-I{work / 'ArduinoJson'}",
                        str(work / "NetworkStartup.cpp"), str(work / "planner/Planner.cpp"),
                        str(work / "planner/TodayFocus.cpp"), str(work / "planner/Agenda.cpp"),
                        str(work / "planner/Calendar.cpp"), str(work / "CrossPointSettings.cpp"),
                        str(work / "CrossPointState.cpp"), str(HERE / "check_today.cpp"), "-o", str(exe)],
                       check=True)
        for case in SCENARIOS:
            subprocess.run([str(exe), case], check=True, timeout=30)
            print(f"PASS today/{case}", flush=True)
    contracts()
    print(f"{len(SCENARIOS) + 2} Today v2 logic scenarios passed; production C++ compiled with no exceptions/RTTI",
          flush=True)


if __name__ == "__main__":
    main()
