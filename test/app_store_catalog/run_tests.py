#!/usr/bin/env python3
"""Host regressions for the store catalog (published "items" and the account's own "mine"):
python3 test/app_store_catalog/run_tests.py

Compiles the production src/apps/StoreCatalogParse.cpp as it is, with -fno-exceptions -fno-rtti
-Werror, next to check_catalog.cpp (which stands in for validId and the category table) and a
heap_caps stub, and runs each scenario in its own process against catalog_sample.json. ArduinoJson
is the project's installed dependency: .pio/libdeps/*/ArduinoJson of this tree, or the directory in
ARDUINOJSON_SRC (its src/ folder). Uses an existing C++20 compiler (native g++/clang++, or WSL
Ubuntu from Windows); nothing is installed or downloaded and temporary files are removed.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

SCENARIOS = [["sample", "catalog_sample.json"], ["no-mine"], ["cap"], ["status"], ["kind"],
             ["bundled", "../../app-sdk/apps/weread-skill/app.json"]]

SOURCES = {
    "src/apps/StoreCatalogParse.cpp": "apps/StoreCatalogParse.cpp",
    "src/apps/StoreCatalogParse.h": "apps/StoreCatalogParse.h",
    "src/apps/AppVersion.h": "apps/AppVersion.h",
    "src/apps/AppStore.h": "apps/AppStore.h",
    "src/apps/AppRegistry.h": "apps/AppRegistry.h",
    "src/apps/AppKind.h": "apps/AppKind.h",
    "src/util/PsramString.h": "util/PsramString.h",
    "lib/hal/SdPaths.h": "SdPaths.h",
}

HEAP_CAPS = """#pragma once
#include <cstddef>
#include <cstdlib>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
inline void* heap_caps_malloc(std::size_t n, unsigned) { return std::malloc(n); }
inline void heap_caps_free(void* p) { std::free(p); }
"""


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
    with tempfile.TemporaryDirectory(prefix=".store-catalog-", dir=HERE) as directory:
        work = Path(directory)
        shutil.copytree(json_src, work / "ArduinoJson")
        for source, dest in SOURCES.items():
            (work / dest).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / source, work / dest)
        (work / "esp_heap_caps.h").write_text(HEAP_CAPS, encoding="utf-8")
        exe = work / "store-catalog-test"
        subprocess.run(prefix + cxx + [
            "-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
            "-I", target(work), "-I", target(work / "ArduinoJson"),
            # bobo-hal on the PC (util/PsramString.h allocates through bobo::mem)
            "-I", target(ROOT / "lib/bobo-hal/include"), "-I", target(ROOT / "lib/bobo-hal/host"), "-pthread",
            target(work / "apps/StoreCatalogParse.cpp"), target(HERE / "check_catalog.cpp"),
            target(ROOT / "lib/bobo-hal/host/bobo_hal_host.cpp"),
            "-o", target(exe)], check=True)
        for case in SCENARIOS:
            args = [case[0]] + [target(HERE / extra) for extra in case[1:]]
            subprocess.run(prefix + [target(exe)] + args, check=True, timeout=60)
            print(f"PASS app_store_catalog/{case[0]}", flush=True)
    print(f"{len(SCENARIOS)} catalog scenarios passed; production StoreCatalogParse.cpp compiled with no "
          "exceptions/RTTI", flush=True)


if __name__ == "__main__":
    main()
