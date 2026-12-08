#!/usr/bin/env python3
"""Host regressions for the API 8 app platform: python3 test/apps_api8/run_tests.py

Compiles the production sources as they are - src/apps/AppPermissions.cpp, src/apps/ReaderEngines.cpp,
src/RecentBooksCore.cpp and src/services/ButtonService.cpp - with -fno-exceptions -fno-rtti -Werror
next to api8_test.cpp, and runs every case in its own process: permission names and the off table,
app.json install rules, reading-engine choice and dispatch, recent.json compatibility, app entries
and pruneMissing, and ButtonService's key lending (App scene, fallback, tracker). ArduinoJson is the
project's installed dependency: .pio/libdeps/*/ArduinoJson of this tree, or ARDUINOJSON_SRC (its src/
folder). Uses an existing C++20 compiler (native g++/clang++, or WSL Ubuntu from Windows); nothing
is installed or downloaded.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

CASES = ["names", "store", "manifest", "engines", "recent-json", "recent-apps", "recent-engines",
         "recent-prune", "lending", "app-scene", "tracker"]
SOURCES = ["src/apps/AppPermissions.cpp", "src/apps/ReaderEngines.cpp", "src/RecentBooksCore.cpp",
           "src/services/ButtonService.cpp"]


def toolchain():
    for name in (os.environ.get("CXX"), "g++", "clang++"):
        if name and shutil.which(shlex.split(name)[0]):
            return shlex.split(name), [], str
    if os.name == "nt" and shutil.which("wsl"):
        prefix = ["wsl", "-d", "Ubuntu", "--exec"]

        def to_wsl(path):
            return subprocess.check_output(prefix + ["wslpath", "-u", str(path)], text=True).strip()

        return ["g++"], prefix, to_wsl
    raise SystemExit("C++20 compiler unavailable; use native g++/clang++ or the existing WSL Ubuntu")


def arduinojson():
    candidates = []
    if os.environ.get("ARDUINOJSON_SRC"):
        candidates.append(Path(os.environ["ARDUINOJSON_SRC"]) / "ArduinoJson.h")
    candidates += sorted(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h"))
    for header in candidates:
        if header.is_file():
            return header.parent
    raise SystemExit("Missing installed ArduinoJson (build once, or set ARDUINOJSON_SRC); nothing was downloaded")


def main():
    cxx, prefix, target = toolchain()
    json_src = arduinojson()
    with tempfile.TemporaryDirectory(prefix=".apps-api8-", dir=HERE) as directory:
        work = Path(directory)
        shutil.copytree(json_src, work / "ArduinoJson")
        exe = work / "api8-test"
        subprocess.run(prefix + cxx + [
            "-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
            "-I", target(work / "ArduinoJson"), "-I", target(ROOT / "src"), "-I", target(ROOT / "src/apps"),
            *[target(ROOT / s) for s in SOURCES], target(HERE / "api8_test.cpp"), "-o", target(exe)], check=True)
        for case in CASES:
            subprocess.run(prefix + [target(exe), case], check=True, timeout=60)
    print(f"{len(CASES)} API 8 cases passed; production sources compiled with no exceptions/RTTI", flush=True)


if __name__ == "__main__":
    main()
