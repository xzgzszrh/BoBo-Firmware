#!/usr/bin/env python3
"""Host-only haptics regression; requires an existing C++17 compiler, no firmware build."""
import os
import re
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
CXX = shlex.split(os.environ.get("CXX", "c++"))


def method(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def weread_methods():
    directory = ROOT / "src/activities/weread"
    source = (directory / "WeReadTabBar.cpp").read_text(encoding="utf-8")
    pieces = ["namespace WeReadTabBar {"]
    for name in ("kSide", "kTabPitch", "kTabsLeft", "kCapsuleW", "kCapsuleH", "kTabCount", "kTabs"):
        pieces.append(re.search(r"constexpr [^;]*\b" + name + r"(?:\[.*?\])? = [^;]*;", source)[0])
    for signature in ("int top(", "Rect capsule(", "int tabsRight(", "int slotWidth(", "bool handleTap("):
        pieces.append(method(source, signature))
    pieces.append("}")
    source = (directory / "WeReadTextActivity.cpp").read_text(encoding="utf-8")
    pieces.append(method(source, "void WeReadTextActivity::loop()"))
    source = (directory / "WeReadShelfActivity.cpp").read_text(encoding="utf-8")
    pieces += [method(source, "void WeReadShelfActivity::turnPage("),
               method(source, "bool WeReadShelfActivity::handleSelectTap(")]
    pieces.append("void WeReadShelfActivity::normalTap() { int tabX = 0, tabY = 0;\n" +
                  method(source, "if (mappedInput.wasScreenTapped(tabX, tabY))") + "\n}")
    source = (directory / "WeReadDiscoverActivity.cpp").read_text(encoding="utf-8")
    pieces += [method(source, "void WeReadDiscoverActivity::nextPage()"),
               method(source, "void WeReadDiscoverActivity::previousPage()")]
    loop = method(source, "void WeReadDiscoverActivity::loop()")
    # Isolate the two online touch branches; network/rendering machinery is not
    # part of this test. Branch bodies and page transitions remain verbatim.
    pieces.append("void WeReadDiscoverActivity::touch() { int x = 0, y = 0, pageDelta = 0;\n"
                  "const bool tapped = mappedInput.wasScreenTapped(x, y);\n" +
                  method(loop, "if (tapped && WeReadTabBar::handleTap(") + "\n" +
                  method(loop[loop.rindex("if (tapped) {"):], "if (tapped)") + "\n}")
    source = (directory / "WeReadMeActivity.cpp").read_text(encoding="utf-8")
    # Include the statistics subpages, not just the main-menu hit regions.
    pieces.append("void WeReadMeActivity::touch() {\n" +
                  method(source, "if (subMenu_ == SubMenu::ReadingStats ||") +
                  "\nint tx = 0, ty = 0;\n" +
                  method(source, "if (mappedInput.wasScreenTapped(tx, ty))") + "\n}")
    source = (directory / "WeReadBookActivity.cpp").read_text(encoding="utf-8")
    pieces.append("void WeReadBookActivity::touch() { int x = 0, y = 0;\n" +
                  method(source, "if (mappedInput.wasScreenTapped(x, y))") + "\n}")
    return "\n\n".join(pieces)


def main():
    with tempfile.TemporaryDirectory(prefix="crosspoint-haptics-") as directory:
        tmp = Path(directory)
        # Byte-for-byte source copies let quoted platform includes resolve to host
        # doubles without modifying firmware or weakening its production headers.
        for name in ("MappedInputManager.cpp", "MappedInputManager.h", "HapticFeedback.h"):
            shutil.copyfile(ROOT / "src" / name, tmp / name)
        common = CXX + [str(ROOT / "src/services/ButtonService.cpp"), "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        f"-I{tmp}", f"-I{HERE / 'stubs'}", f"-I{ROOT / 'lib/hal'}", f"-I{ROOT / 'src'}",
                        f"-I{ROOT / 'lib/bobo-hal/include'}", f"-I{ROOT / 'lib/bobo-hal/host'}"]  # bobo::input
        for mode, flags in (
            ("s3", ["-DFREEINK_DEVICE_METALIO_EINK4=1"]),
            ("s31", ["-DFREEINK_DEVICE_METALIO_EINK4PLUS=1"]),
            ("disabled", ["-DFREEINK_CAP_HAPTIC=0"]),
            ("emulated", ["-DCROSSPOINT_EMULATED=1"]),
        ):
            binary = tmp / mode
            subprocess.run(common + flags + [str(HERE / "HapticPolicyTest.cpp"),
                           str(tmp / "MappedInputManager.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
        source = (ROOT / "src/activities/ActivityManager.cpp").read_text(encoding="utf-8")
        (tmp / "ActivityDispatch.inc").write_text(
            method(source, "void ActivityManager::dispatchBufferedInput()") + "\n" +
            method(source, "bool ActivityManager::reservesPlaybackButtons() const"), encoding="utf-8")
        binary = tmp / "dispatch"
        subprocess.run(common + [str(HERE / "ActivityDispatchTest.cpp"),
                       str(tmp / "MappedInputManager.cpp"), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
        (tmp / "WeReadTouch.inc").write_text(weread_methods(), encoding="utf-8")
        for mode, flag in (("s3", "-DFREEINK_DEVICE_METALIO_EINK4=1"),
                           ("s31", "-DFREEINK_DEVICE_METALIO_EINK4PLUS=1")):
            binary = tmp / ("weread-" + mode)
            subprocess.run(common + [flag, str(HERE / "WeReadTouchTest.cpp"),
                           str(tmp / "MappedInputManager.cpp"), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
    print("All haptic policy regressions passed", flush=True)


if __name__ == "__main__":
    main()
