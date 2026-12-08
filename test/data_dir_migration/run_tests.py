#!/usr/bin/env python3
"""Host test of the SD data folder move (/.crosspoint -> /.bobo, src/util/DataDirMigration.cpp).

Builds the real decision code with check_migration.cpp, which stands a temp folder tree in for the
card. Needs a C++20 compiler: native g++/clang++, or g++ in an existing WSL Ubuntu.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent


def main():
    compiler = shutil.which(os.environ.get("CXX", "g++")) or shutil.which("clang++")
    prefix = []

    def target(path):
        return str(path)

    if not compiler:
        if os.name == "nt" and shutil.which("wsl"):
            prefix = ["wsl", "-d", "Ubuntu", "--exec"]
            compiler = "g++"

            def target(path):  # noqa: F811
                return subprocess.check_output(prefix + ["wslpath", "-u", str(path)], text=True, encoding="utf-8",
                                               errors="replace").strip()
        else:
            raise SystemExit("C++20 compiler unavailable; native G++/Clang or existing WSL Ubuntu required")
    with tempfile.TemporaryDirectory(prefix=".datadir-", dir=HERE) as directory:
        work = Path(directory)
        exe = work / "check_migration"
        command = prefix + [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pedantic", "-O1",
                            "-I", target(ROOT / "lib/hal"), "-I", target(ROOT / "src"),
                            target(ROOT / "src/util/DataDirMigration.cpp"), target(HERE / "check_migration.cpp"),
                            "-o", target(exe)]
        result = subprocess.run(command, text=True, encoding="utf-8", errors="replace", capture_output=True, timeout=300)
        if result.returncode:
            print(" ".join(command), result.stdout, result.stderr, sep="\n")
            return 1
        result = subprocess.run(prefix + [target(exe), target(work / "card")], text=True, encoding="utf-8",
                                errors="replace", capture_output=True, timeout=120)
        print(result.stdout, end="")
        if result.returncode:
            print(result.stderr, end="")
        return result.returncode


if __name__ == "__main__":
    sys.exit(main())
