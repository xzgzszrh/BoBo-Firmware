#!/usr/bin/env python3
"""Host regressions for the check-in's install_app task (src/apps/InstallTask.cpp):
python3 test/install_task/run_tests.py

Compiles the production InstallTask.cpp as it is (C++20, -fno-exceptions -fno-rtti -Wall -Wextra
-Werror) next to check_install_task.cpp, with nothing but ArduinoJson: the installed dependency in
.pio/libdeps/*/ArduinoJson of this tree, or the directory in ARDUINOJSON_SRC (its src/ folder). Each
scenario runs in its own process. Uses an existing C++20 compiler (native g++/clang++, or WSL Ubuntu
from Windows); nothing is installed or downloaded and temporary files are removed.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

SCENARIOS = ["parse", "ids", "failures", "results", "queue", "update", "notice"]

SOURCES = {
    "src/apps/InstallTask.cpp": "apps/InstallTask.cpp",
    "src/apps/AppVersion.cpp": "apps/AppVersion.cpp",
    "src/apps/AppVersion.h": "apps/AppVersion.h",
    "src/apps/AppInUse.h": "apps/AppInUse.h",
    "src/apps/AppFolderSwap.h": "apps/AppFolderSwap.h",
    "src/apps/InstallTask.h": "apps/InstallTask.h",
}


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
    with tempfile.TemporaryDirectory(prefix=".install-task-", dir=HERE) as directory:
        work = Path(directory)
        for source, dest in SOURCES.items():
            (work / dest).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / source, work / dest)
        exe = work / "install-task-test"
        subprocess.run(prefix + cxx + [
            "-std=c++20", "-O1", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
            "-I", target(work), "-I", target(json_src),
            target(work / "apps/AppVersion.cpp"), target(work / "apps/InstallTask.cpp"), target(HERE / "check_install_task.cpp"),
            target(HERE / "check_update.cpp"), "-o", target(exe)], check=True)
        for case in SCENARIOS:
            subprocess.run(prefix + [target(exe), case], check=True, cwd=work, timeout=60)
            print(f"PASS install_task/{case}", flush=True)
    print(f"{len(SCENARIOS)} install_app scenarios passed (production task, version, foreground and folder-swap policies)",
          flush=True)


if __name__ == "__main__":
    main()
