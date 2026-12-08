"""2.5.5 reader / home defaults: python3 test/reader_home_defaults/run.py

1. defaults.cpp against the real CrossPointSettings.h: a device without a settings file (new, or after a
   factory reset) opens the Today page on 最近阅读 in the focus slot and the lower module.
2. Source contracts: a saved choice is kept and only a missing / invalid value falls back to that default;
   the reader toolbar is always the contrasting style, with no setting, serial switch or strings left, so
   an older file's "readerToolbarStyle" key is simply never read.
Host only: ArduinoJson from the project's installed dependencies (or ARDUINOJSON_INCLUDE); nothing is
downloaded or installed.
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

STUBS = {
    "Arduino.h": "#pragma once\n",
    "Logging.h": "#pragma once\n#define LOG_ERR(...) ((void)0)\n",
    "I18nKeys.h": "#pragma once\n#include <cstdint>\nenum class Language : uint8_t { EN = 0, ZH_CN = 1 };\n"
                  "enum class StrId : uint16_t { STR_NONE };\n",
}


def arduino_json():
    if os.environ.get("ARDUINOJSON_INCLUDE"):
        return Path(os.environ["ARDUINOJSON_INCLUDE"])
    found = next(iter(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h")), None)
    if not found:
        raise SystemExit("Missing installed ArduinoJson dependency; no dependency was downloaded")
    return found.parent


def defaults():
    cxx = os.environ.get("CXX", "c++")
    if not shutil.which(cxx):
        raise SystemExit(f"Missing host C++ compiler: {cxx}; no tools were installed")
    with tempfile.TemporaryDirectory(prefix="reader-home-defaults-") as directory:
        work = Path(directory)
        for name, text in STUBS.items():
            (work / name).write_text(text, encoding="utf-8")
        exe = work / "defaults"
        subprocess.run([cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", f"-I{work}", f"-I{ROOT / 'src'}",
                        f"-I{ROOT / 'lib/Epub'}", f"-I{ROOT / 'lib/Serialization'}", f"-I{ROOT / 'lib/hal'}",
                        f"-I{arduino_json()}", str(ROOT / "test/reader_home_defaults/defaults.cpp"), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def contracts():
    settings = read("src/CrossPointSettings.cpp")
    for field, default in (("todayFocus", "TODAY_FOCUS_READING"), ("todayLower", "TODAY_LOWER_READING")):
        # Saved value first; missing / out of range -> the new default (both fallbacks).
        pattern = (rf"{field}\s*=\s*clamp\(doc\[\"{field}\"\]\s*\|\s*\(uint8_t\){default},\s*\w+_COUNT,"
                   rf"\s*\(uint8_t\){default}\);")
        assert re.search(pattern, settings), f"{field} loads with the {default} fallback"
        assert f'doc["{field}"] = {field};' in settings, f"{field} is still saved by value"
    assert "TODAY_LOWER_READING" in read("src/components/TodayHomeUi.cpp").split("void TodayHomeUi::setLower")[1][:400]
    print("PASS contracts/home-default-recent-reading-saved-choice-kept", flush=True)

    # The toolbar setting is gone everywhere; only a comment names the ignored legacy key.
    hits = []
    for path in list((ROOT / "src").rglob("*.[ch]*")) + list((ROOT / "lib/I18n/translations").glob("*.yaml")):
        for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            code = line.split("//")[0]
            if re.search(r"readerToolbarStyle|READER_TOOLBAR_|STR_READER_TOOLBAR", code):
                hits.append(f"{path.relative_to(ROOT)}:{number}")
    assert not hits, f"reader toolbar setting still referenced: {hits}"
    assert "readerToolbarStyle" not in settings, "the settings file code never reads or writes the legacy key"
    assert '"TOOLBAR:' not in read("src/activities/boboread/BoBoReadActivity.cpp"), "serial switch removed"
    toolbar = read("src/activities/reader/EpubReaderActivityToolbar.cpp")
    assert len(re.findall(r"model\.dark\s*=", toolbar)) == 1 and "model.dark = true;" in toolbar
    assert re.search(r"bool dark = true;", read("src/activities/reader/ReaderToolbarUi.h"))
    print("PASS contracts/reader-toolbar-forced-contrast-no-setting", flush=True)


if __name__ == "__main__":
    defaults()
    contracts()
    print("3 reader/home default checks passed", flush=True)
