#!/usr/bin/env python3
"""Host checks and previews of the Braun v2 我的 and 应用 pages:

    python3 test/braun_me_apps/run_tests.py [--preview DIR]

For each board density (S3 480x800, Plus 684x1216) compiles MeAppsUiTest.cpp
with the production renderer primitives, UiChrome, BraunKeys, MePageUi,
ReadingStatsCore and TimeUtils, the built-in UI and digits fonts (glyph
tables plus FontDecompressor / InflateReader / uzlib, so text is the real
glyphs), and verbatim extracts of MainTabBarHelper.h (tab bar, Apps orb),
MeActivity::metrics() and AppsActivity's constants, drawGrillePlate() and
grid(). The binary checks that 我的 fits above the orb's ring on both boards,
that its touch targets are large and disjoint, where the numerals, the
setting rows, keys and spec plate land, and that every glyph exists in the fonts.

--preview DIR also writes me-*.png, me-cursor-*.png and apps-*.png (1 bpp,
the header band approximated) into DIR. Uses an existing C/C++ compiler
(native, or WSL Ubuntu from Windows); nothing is installed.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import tempfile
import zlib

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

# Built per density with -Werror.
CXX_SOURCES = [
    "src/components/BraunKeys.cpp", "src/components/MePageUi.cpp",
    "src/components/UiChrome.cpp", "src/reading/ReadingStatsCore.cpp", "src/util/TimeUtils.cpp",
]
# The font pipeline, built once and as-is (firmware code tuned for the device toolchain).
LIB_SOURCES = [
    "lib/EpdFont/EpdFont.cpp", "lib/EpdFont/EpdFontFamily.cpp", "lib/EpdFont/FontDecompressor.cpp",
    "lib/InflateReader/InflateReader.cpp", "lib/Utf8/Utf8.cpp", "lib/bobo-hal/host/bobo_hal_host.cpp",
]
INCLUDES = [
    "test/braun_me_apps/stubs", "lib/EpdFont", "lib/InflateReader", "lib/uzlib/src",
    "lib/Utf8", "freeink-sdk/libs/assets/Icons/include", "src", "lib/bobo-hal/include", "lib/bobo-hal/host",
]


def method(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def extracts(work):
    tab = (ROOT / "src/components/MainTabBarHelper.h").read_text(encoding="utf-8")
    start, end = tab.index("namespace MainTabBarHelper {"), tab.index("inline MainTab tabAt(")
    (work / "TabBar.inc").write_text(tab[start:end] + "}  // namespace MainTabBarHelper\n", encoding="utf-8")

    me = (ROOT / "src/activities/home/MeActivity.cpp").read_text(encoding="utf-8")
    (work / "MeMetrics.inc").write_text(method(me, "meui::Metrics MeActivity::metrics() const"), encoding="utf-8")

    apps = (ROOT / "src/activities/apps/AppsActivity.cpp").read_text(encoding="utf-8")
    anon = apps[apps.index("namespace {"):apps.index("}  // namespace")]
    constants = "\n".join(re.findall(r"^constexpr (?:int|size_t) k\w+ = [^;]+;", anon, flags=re.M))
    text = ("namespace chrome = ui::chrome;\n" + constants + "\n" + method(apps, "void drawGrillePlate(") +
            method(apps, "AppsActivity::Grid AppsActivity::grid() const"))
    (work / "AppsGrid.inc").write_text(text, encoding="utf-8")

    gfx = work / "gfx"
    gfx.mkdir()
    for name in ("GfxRenderer.h", "GfxRendererInternal.h", "GfxRendererPrimitives.cpp", "InkCanvas.h"):
        shutil.copyfile(ROOT / "lib/GfxRenderer" / name, gfx / name)
    for stub in (ROOT / "test/gfx_primitives/stubs/gfx").iterdir():
        shutil.copyfile(stub, gfx / stub.name)
    renderer = (ROOT / "lib/GfxRenderer/GfxRenderer.cpp").read_text(encoding="utf-8")
    (gfx / "ScreenSize.inc").write_text("".join(method(renderer, s) for s in (
        "int GfxRenderer::getScreenWidth() const", "int GfxRenderer::getScreenHeight() const")), encoding="utf-8")


def toolchain():
    for cxx, cc in ((os.environ.get("CXX"), os.environ.get("CC") or "cc"), ("g++", "gcc"), ("clang++", "clang")):
        if cxx and shutil.which(shlex.split(cxx)[0]) and shutil.which(shlex.split(cc)[0]):
            return shlex.split(cxx), shlex.split(cc), [], str
    if os.name == "nt" and shutil.which("wsl"):
        prefix = ["wsl", "-d", "Ubuntu", "--exec"]

        def to_wsl(path):
            return subprocess.check_output(prefix + ["wslpath", "-u", str(path)], text=True).strip()

        return ["g++"], ["gcc"], prefix, to_wsl
    raise SystemExit("C/C++ compiler unavailable; use native gcc/g++ or clang, or the existing WSL Ubuntu")


def pbm_to_png(source, target):
    data = source.read_bytes()
    header = data.split(b"\n", 2)
    width, height = map(int, header[1].split())
    pixels = header[2]
    stride = (width + 7) // 8
    raw = b"".join(b"\x00" + bytes(255 - b for b in pixels[y * stride:(y + 1) * stride]) for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 1, 0, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    target.write_bytes(png)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--preview", type=Path, help="write PNG previews into this directory")
    args = parser.parse_args()
    cxx, cc, prefix, target = toolchain()
    with tempfile.TemporaryDirectory(prefix=".braun-me-apps-", dir=HERE) as directory:
        work = Path(directory)
        extracts(work)
        includes = ["-I", target(work / "gfx"), "-I", target(work)]
        for path in INCLUDES:
            includes += ["-I", target(ROOT / path)]
        objects = [work / "tinflate.o"]
        subprocess.run(prefix + cc + ["-O1", "-w", "-c", target(ROOT / "lib/uzlib/src/tinflate.c"), "-I",
                                      target(ROOT / "lib/uzlib/src"), "-o", target(objects[0])], check=True)
        for source in LIB_SOURCES:
            objects.append(work / (Path(source).stem + ".o"))
            subprocess.run(prefix + cxx + ["-std=c++20", "-O1", "-w", "-include", "cstring", "-fno-exceptions",
                                           "-fno-rtti", *includes, "-c", target(ROOT / source), "-o",
                                           target(objects[-1])], check=True)
        for large, name in ((0, "s3"), (1, "plus")):
            exe = work / f"me-apps-{name}"
            subprocess.run(prefix + cxx + [
                "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-maybe-uninitialized",
                "-Wno-missing-field-initializers", "-fno-exceptions", "-fno-rtti",
                f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}", *includes, target(HERE / "MeAppsUiTest.cpp"),
                *[target(ROOT / s) for s in CXX_SOURCES], *[target(o) for o in objects], "-o", target(exe)],
                check=True)
            if args.preview:
                out = work / f"out-{name}"
                out.mkdir()
                subprocess.run(prefix + [target(exe), "preview", target(out)], check=True, timeout=120)
                args.preview.mkdir(parents=True, exist_ok=True)
                for pbm in sorted(out.glob("*.pbm")):
                    png = args.preview / f"{pbm.stem}-{name}.png"
                    pbm_to_png(pbm, png)
                    print(f"wrote {png}", flush=True)
            else:
                subprocess.run(prefix + [target(exe), "check"], check=True, timeout=120)
    print("Braun v2 我的 / 应用 host checks passed on both boards", flush=True)


if __name__ == "__main__":
    main()
