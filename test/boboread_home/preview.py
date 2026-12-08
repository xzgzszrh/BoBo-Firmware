#!/usr/bin/env python3
"""Host previews of BoBo阅读's pages: python3 test/boboread_home/preview.py <out-dir> [--before]

Draws 主页 (both screens), 书库 (covers and list), 搜索 and the reader's chrome over a sample page
with the production page code (BoBoHomeUi / BoBoLibraryUi / BoBoSearchUi / BoBoFlatUi /
ReaderChromeUi, unchanged) into test/today_ui's host
panel (the production GfxRenderer primitives and the board's bitmap UI fonts), for S3 480x800 and
Plus 684x1216, as <out-dir>/<board>-<page>.png. --before draws the pages of HEAD instead (the
round-3 home and library), from the HEAD copies of src/activities/boboread.

Host renders, not device screenshots: covers are placeholders or flat black art, and the large
page title uses the 15 pt bitmap face (the device sets it at 17 / 23 pt through TtfEpdFont).

Needs g++ (native, or WSL Ubuntu from Windows). The old bitmap UI fonts and the HEAD copies come
from git; where git cannot read the checkout (WSL on a Windows checkout), point BOBOREAD_HOSTCACHE
at a folder holding builtinFonts/bobo_ui_{8,10,12,15}.h and before/activities/boboread/*.
"""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
TODAY = ROOT / "test/today_ui"

spec = importlib.util.spec_from_file_location("today_ui_run", TODAY / "run_tests.py")
T = importlib.util.module_from_spec(spec)
spec.loader.exec_module(T)

EXTRA_STUBS = {
    "util/TimeUtils.h": """#pragma once
#include <cstdint>
#include <ctime>
namespace TimeUtils {
inline bool getLocalDateTime(uint32_t, std::tm&) { return false; }
inline uint32_t getCurrentValidTimestamp() { return 0; }
}  // namespace TimeUtils
""",
}

BEFORE_FILES = ["BoBoFlatLayout.h", "BoBoFlatUi.h", "BoBoFlatUi.cpp", "BoBoHomeUi.h", "BoBoHomeUi.cpp",
                "BoBoReadHome.h", "BoBoLibraryUi.h", "BoBoLibraryUi.cpp", "BoBoReadUi.h", "BoBoReadUi.cpp"]


def git_show(rev_path, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    with dest.open("wb") as out:
        return subprocess.run(["git", "show", rev_path], cwd=ROOT, stdout=out, stderr=subprocess.DEVNULL).returncode == 0


def assets(work, before):
    cache = Path(os.environ["BOBOREAD_HOSTCACHE"]) if os.environ.get("BOBOREAD_HOSTCACHE") else None
    for size in (8, 10, 12, 15):
        name = f"builtinFonts/bobo_ui_{size}.h"
        dest = work / name
        if cache and (cache / name).is_file():
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(cache / name, dest)
        elif not git_show(f"3efb600a~1:lib/EpdFont/{name}", dest):
            raise SystemExit(f"{name}: no git and no BOBOREAD_HOSTCACHE")
    if before:
        for name in BEFORE_FILES:
            dest = work / "before/activities/boboread" / name
            src = cache / "before/activities/boboread" / name if cache else None
            if src and src.is_file():
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src, dest)
            elif not git_show(f"HEAD:src/activities/boboread/{name}", dest):
                raise SystemExit(f"HEAD {name}: no git and no BOBOREAD_HOSTCACHE")


def build(work, large, before):
    sources_dir = work / "before/activities/boboread" if before else ROOT / "src/activities/boboread"
    includes = []
    paths = [work / "stubs"] + ([work / "before"] if before else []) + [
        work, work / "gfx", ROOT / "lib/GfxRenderer", TODAY, ROOT / "src", ROOT / "lib/I18n", ROOT / "lib/EpdFont",
        ROOT / "lib/Utf8", ROOT / "lib/uzlib/src", work / "Memory", ROOT / "lib/hal",
        ROOT / "freeink-sdk/libs/assets/Icons/include", ROOT / "lib/bobo-hal/include", ROOT / "lib/bobo-hal/host"]
    for path in paths:
        includes += ["-I", str(path)]
    base = ["-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", f"-DFREEINK_DEVICE_METALIO_EINK4PLUS={large}",
            "-DSIMULATOR"] + includes
    strict = ["-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-missing-field-initializers"]
    out = work / f"obj-{large}-{int(before)}"
    out.mkdir()
    jobs, objects = [], []

    def compile_one(compiler, flags, source, name):
        obj = out / (name + ".o")
        objects.append(obj)
        jobs.append(subprocess.Popen(compiler + flags + ["-c", str(source), "-o", str(obj)], cwd=ROOT))

    compile_one(["gcc"], ["-O1", "-w", "-I", str(ROOT / "lib/uzlib/src")], ROOT / "lib/uzlib/src/tinflate.c", "tinflate")
    for i, source in enumerate([TODAY / "HostRenderer.cpp", ROOT / "src/components/UiChrome.cpp",
                                ROOT / "src/components/BraunKeys.cpp", ROOT / "lib/EpdFont/EpdFont.cpp",
                                ROOT / "lib/EpdFont/EpdFontFamily.cpp", ROOT / "lib/Utf8/Utf8.cpp"]):
        compile_one(["g++"], base + ["-w"], source, f"lib{i}")
    pages = ["BoBoFlatUi.cpp", "BoBoReadUi.cpp", "BoBoHomeUi.cpp", "BoBoLibraryUi.cpp"]
    if not before and (sources_dir / "BoBoSearchUi.cpp").is_file():
        pages.append("BoBoSearchUi.cpp")
    for i, name in enumerate(pages):
        compile_one(["g++"], base + strict, sources_dir / name, f"page{i}")
    if not before:
        compile_one(["g++"], base + strict, ROOT / "src/activities/reader/ReaderChromeUi.cpp", "reader0")
        # The frosted backdrop under 目录 / 更多: the production code, the host's own memory stubs last.
        compile_one(["g++"], base + strict, ROOT / "src/components/Frost.cpp", "frost0")
        compile_one(["g++"], base + ["-w"], HERE / "frost_shim.cpp", "frost1")
    main = HERE / ("preview_before.cpp" if before else "preview_main.cpp")
    compile_one(["g++"], base + strict, main, "main")
    failed = [job.args for job in jobs if job.wait() != 0]
    if failed:
        raise SystemExit(f"{len(failed)} compile step(s) failed")
    binary = work / f"preview-{large}-{int(before)}"
    subprocess.run(["g++"] + [str(o) for o in objects] + ["-o", str(binary)], check=True, cwd=ROOT)
    return binary


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    before = "--before" in sys.argv[1:]
    if not args:
        raise SystemExit(__doc__)
    preview = Path(args[0]).resolve()
    preview.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".boboread-preview-", dir=HERE) as directory:
        work = Path(directory)
        T.prepare(work)
        for name, text in EXTRA_STUBS.items():
            T.write(work / "stubs" / name, text)
        assets(work, before)
        for large, board in ((0, "s3"), (1, "plus")):
            binary = build(work, large, before)
            subprocess.run([str(binary), str(preview), board + ("-before" if before else "")], check=True, cwd=ROOT)
    print(f"previews: {preview}")


if __name__ == "__main__":
    main()
