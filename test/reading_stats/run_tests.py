#!/usr/bin/env python3
"""Host regressions for 阅读统计: python3 test/reading_stats/run_tests.py

Compiles the production src/reading/ReadingStatsCore.cpp as it is, with -fno-exceptions -fno-rtti
-Werror, next to ReadingStatsTest.cpp, and runs each scenario in its own process. Then
simulate_time_accounting.py checks its own model of the counting rules and replays random traces
through the core (ReadingStatsTest replay), comparing what both filed. Uses an existing C++20
compiler (native g++/clang++, or WSL Ubuntu from Windows); nothing is installed and temporary
files are removed.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

SCENARIOS = ["calendar", "clock", "ring", "streaks", "books", "file", "pending", "sessions", "synced"]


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


def main():
    cxx, prefix, target = toolchain()
    with tempfile.TemporaryDirectory(prefix=".reading-stats-", dir=HERE) as directory:
        work = Path(directory)
        exe = work / "reading-stats-test"
        subprocess.run(prefix + cxx + [
            "-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
            "-I", target(ROOT / "src"), target(ROOT / "src/reading/ReadingStatsCore.cpp"),
            target(HERE / "ReadingStatsTest.cpp"), "-o", target(exe)], check=True)
        for case in SCENARIOS:
            subprocess.run(prefix + [target(exe), case], check=True, timeout=60)
            print(f"PASS reading_stats/{case}", flush=True)
        replay = " ".join(shlex.quote(part) for part in prefix + [target(exe), "replay"])
        subprocess.run([sys.executable, str(HERE / "simulate_time_accounting.py"), "--replay", replay], check=True)
    print(f"{len(SCENARIOS)} scenarios passed; the model and the core agree; production C++ compiled with no "
          "exceptions/RTTI", flush=True)


if __name__ == "__main__":
    main()
