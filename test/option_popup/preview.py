#!/usr/bin/env python3
"""Host previews of the popup card: python3 test/option_popup/preview.py <out-dir>

Draws components/OptionPopup.h (unchanged) over a sample reader page into test/today_ui's host panel
(the production GfxRenderer primitives and the board's bitmap UI fonts) for S3 480x800 and Plus
684x1216, as <out-dir>/<board>-<scene>.png: a list of 5 options (touch board, then a button board
whose cursor moved), message dialogs with 1, 2 and 3 buttons, a headline dialog and a 16-option list.
Every scene is also driven through handleInput: a tap on each option's centre fires that option, a
tap on the title keeps the popup open, a tap outside the card closes it without firing, a touch-down
moves the cursor. Prints each card's geometry; exits non-zero on a failed check.

Host renders, not device screenshots (bitmap UI faces, no frosted background). Needs g++ (native, or
WSL Ubuntu from Windows); the bitmap UI fonts come from git or BOBOREAD_HOSTCACHE, as in
test/boboread_home/preview.py.
"""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


P = load("boboread_preview", ROOT / "test/boboread_home/preview.py")
T = P.T

# Doubles for what OptionPopup.h includes beyond the drawing code; they take precedence over
# test/today_ui's stubs (whose OptionPopup.h double is removed so the real header is compiled).
STUBS = {
    "I18n.h": """#pragma once
#include <cstdint>
enum class StrId : uint16_t { STR_BACK, STR_SELECT, STR_DIR_UP, STR_DIR_DOWN };
class I18n {
 public:
  static I18n& getInstance() {
    static I18n instance;
    return instance;
  }
  const char* get(StrId id) const {
    static const char* const kText[] = {"返回", "选择", "上", "下"};
    return kText[static_cast<int>(id)];
  }
};
#define tr(id) I18n::getInstance().get(StrId::id)
#define I18N I18n::getInstance()
""",
    "bobo/input.h": """#pragma once
// The preview picks the board kind per scene (preview_main.cpp).
namespace bobo::input {
bool boardHasTouch();
}
""",
    "MappedInputManager.h": """#pragma once
// Input double: one queued tap, touch-down, button press or release at a time.
class MappedInputManager {
 public:
  enum class Button { Back, Confirm, Left, Right, Up, Down, Power, PageBack, PageForward, NavNext, NavPrevious };
  struct Labels {
    const char *btn1, *btn2, *btn3, *btn4;
  };
  void queueTap(int x, int y) { tap_ = true, x_ = x, y_ = y; }
  void queueTouchDown(int x, int y) { down_ = true, x_ = x, y_ = y; }
  void queuePress(Button b) { press_ = true, pressed_ = b; }
  void queueRelease(Button b) { release_ = true, released_ = b; }
  bool wasScreenTapped(int& x, int& y) const { return take(tap_, x, y); }
  bool wasScreenTouchDown(int& x, int& y) const { return take(down_, x, y); }
  bool wasPressed(Button b) const { return take(press_, pressed_, b); }
  bool wasReleased(Button b) const { return take(release_, released_, b); }
  bool hasTouch() const { return true; }
  Labels mapLabels(const char* a, const char* b, const char* c, const char* d) const { return {a, b, c, d}; }

 private:
  bool take(bool& flag, int& x, int& y) const {
    if (!flag) return false;
    flag = false, x = x_, y = y_;
    return true;
  }
  static bool take(bool& flag, const Button queued, const Button asked) {
    if (!flag || queued != asked) return false;
    flag = false;
    return true;
  }
  mutable bool tap_ = false, down_ = false, press_ = false, release_ = false;
  int x_ = 0, y_ = 0;
  Button pressed_ = Button::Back, released_ = Button::Back;
};
""",
    "components/UiAppHelpers.h": """#pragma once
// What OptionPopup takes from components/UiAppHelpers.h: the touch snapshot (taps and touch-downs).
#include <FreeInkUICore.h>
#include "HapticFeedback.h"
#include "MappedInputManager.h"
inline freeink::ui::InputSnapshot touchSnapshotFrom(const MappedInputManager& input, bool = false) {
  freeink::ui::InputSnapshot snap{};
  int x = 0, y = 0;
  if (input.wasScreenTouchDown(x, y)) {
    snap.touchPressed = true;
    snap.touchX = static_cast<int16_t>(x);
    snap.touchY = static_cast<int16_t>(y);
  }
  if (input.wasScreenTapped(x, y)) {
    snap.touchReleased = true;
    snap.touchX = static_cast<int16_t>(x);
    snap.touchY = static_cast<int16_t>(y);
  }
  return snap;
}
""",
}


def build(work, large):
    includes = []
    for path in [work / "popup-stubs", work / "stubs", work, work / "gfx", ROOT / "lib/GfxRenderer", T.HERE,
                 ROOT / "src", ROOT / "lib/EpdFont", ROOT / "lib/Utf8", ROOT / "lib/uzlib/src", work / "Memory",
                 ROOT / "lib/hal", ROOT / "freeink-sdk/libs/ui/FreeInkUI/include",
                 ROOT / "freeink-sdk/libs/assets/Icons/include", ROOT / "lib/bobo-hal/include"]:
        includes += ["-I", str(path)]
    base = ["-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}",
            "-DSIMULATOR"] + includes
    strict = ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-missing-field-initializers"]
    out = work / f"obj-{large}"
    out.mkdir()
    jobs, objects = [], []

    def compile_one(compiler, flags, source, name):
        obj = out / (name + ".o")
        objects.append(obj)
        jobs.append(subprocess.Popen(compiler + flags + ["-c", str(source), "-o", str(obj)], cwd=ROOT))

    compile_one(["gcc"], ["-O1", "-w", "-I", str(ROOT / "lib/uzlib/src")], ROOT / "lib/uzlib/src/tinflate.c", "tinflate")
    for i, source in enumerate([T.HERE / "HostRenderer.cpp", ROOT / "src/components/UiChrome.cpp",
                                ROOT / "src/components/BraunKeys.cpp", ROOT / "lib/EpdFont/EpdFont.cpp",
                                ROOT / "lib/EpdFont/EpdFontFamily.cpp", ROOT / "lib/Utf8/Utf8.cpp",
                                ROOT / "src/activities/boboread/BoBoFlatUi.cpp",
                                ROOT / "src/activities/boboread/BoBoReadUi.cpp"]):
        compile_one(["g++"], base + ["-w"], source, f"lib{i}")
    compile_one(["g++"], base + strict, HERE / "preview_main.cpp", "main")
    failed = [job.args for job in jobs if job.wait() != 0]
    if failed:
        raise SystemExit(f"{len(failed)} compile step(s) failed")
    binary = work / f"popup-{large}"
    subprocess.run(["g++"] + [str(o) for o in objects] + ["-o", str(binary)], check=True, cwd=ROOT)
    return binary


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    preview = Path(sys.argv[1]).resolve()
    preview.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".option-popup-", dir=HERE) as directory:
        work = Path(directory)
        T.prepare(work)
        (work / "stubs/components/OptionPopup.h").unlink()
        for name, text in P.EXTRA_STUBS.items():
            T.write(work / "stubs" / name, text)
        for name, text in STUBS.items():
            T.write(work / "popup-stubs" / name, text)
        P.assets(work, False)
        for large, board in ((0, "s3"), (1, "plus")):
            binary = build(work, large)
            subprocess.run([str(binary), str(preview), board], check=True, cwd=ROOT)
    print(f"previews: {preview}")


if __name__ == "__main__":
    main()
