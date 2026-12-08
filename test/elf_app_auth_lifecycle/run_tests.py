#!/usr/bin/env python3
"""Offline host runner; all generated files stay in build/elf-app-auth-lifecycle.

Windows uses the already-installed WSL Ubuntu G++; POSIX uses CXX or g++.
Both modes compile the REAL production cpp as a separate translation unit.
The held-frame diagnostic is reported separately, never relabelled a passing test.
No package manager, CMake download, network, hardware, or production source edits.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
OUT = ROOT / "build" / "elf-app-auth-lifecycle"
TMP = OUT / "tmp"


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    TMP.mkdir(exist_ok=True)
    env = os.environ.copy()
    env.update(TMP=str(TMP), TEMP=str(TMP), TMPDIR=str(TMP), PYTHONDONTWRITEBYTECODE="1")
    if os.name == "nt":
        prefix = ["wsl", "-d", "Ubuntu", "--exec"]
        root = subprocess.check_output(prefix + ["wslpath", "-u", str(ROOT)],
                                       text=True, env=env, cwd=ROOT).strip()
        compiler = "g++"
    else:
        prefix = []
        root = str(ROOT)
        compiler = os.environ.get("CXX", "g++")
    def target(path: Path) -> str:
        return root + "/" + path.relative_to(ROOT).as_posix()
    runtime = ["env", "TMPDIR=" + target(TMP), "TMP=" + target(TMP), "TEMP=" + target(TMP),
               "ASAN_OPTIONS=detect_leaks=1:halt_on_error=1",
               "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"]
    def execute(args: list[str], log: Path, timeout: int = 180) -> subprocess.CompletedProcess:
        command = prefix + runtime + args
        print("+", shlex.join(command), flush=True)
        result = subprocess.run(command, cwd=OUT, env=env, text=True, encoding="utf-8",
                                errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=timeout)
        log.write_text(result.stdout, encoding="utf-8")
        print(result.stdout, end="", flush=True)
        return result

    production = [ROOT / "src/activities/apps/ElfAppActivity.cpp",
                  ROOT / "src/activities/apps/ElfAppActivity.h",
                  ROOT / "lib/Memory/Memory.h", ROOT / "app-sdk/include/bobo_app.h"]
    hashes = {p.relative_to(ROOT).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
              for p in production}
    results = {"production_sha256": hashes, "modes": [], "network_or_hardware": False,
               "cmake_executed": False, "started_unix": int(time.time())}
    version = execute([compiler, "--version"], OUT / "compiler.log")
    if version.returncode:
        return version.returncode
    results["compiler"] = next((line for line in version.stdout.splitlines() if "g++ (" in line or "clang version" in line), version.stdout.strip())
    common = [compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wformat=2", "-pedantic",
              "-fno-exceptions", "-fno-rtti"]
    for include in [HERE / "stubs", ROOT / "src", ROOT / "lib/Memory", ROOT / "app-sdk/include"]:
        common += ["-I", target(include)]
    sources = [target(HERE / "test.cpp"), target(production[0])]
    modes = [
        ("asan-ubsan", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                        "-fno-sanitize-recover=all"]),
        ("release", ["-O2", "-DNDEBUG"]),
    ]
    status = 0
    for name, flags in modes:
        binary = OUT / ("elf-app-auth-lifecycle-" + name)
        item = {"name": name, "flags": flags, "compile": "NOT_RUN", "tests": "NOT_RUN",
                "held_frame_diagnostic": "NOT_RUN"}
        results["modes"].append(item)
        compiled = execute(common + flags + sources + ["-o", target(binary)], OUT / (name + "-build.log"))
        item["compile_exit"] = compiled.returncode
        item["compile"] = "PASS" if compiled.returncode == 0 else "FAIL"
        if compiled.returncode:
            status = 1
            continue
        tested = execute([target(binary)], OUT / (name + "-test.log"), 30)
        item["test_exit"] = tested.returncode
        item["tests"] = "PASS" if tested.returncode == 0 else "FAIL"
        if tested.returncode:
            status = 1
            continue
        diagnostic = execute([target(binary), "--probe-held-frame-destruction"],
                             OUT / (name + "-held-frame.log"), 30)
        item["diagnostic_exit"] = diagnostic.returncode
        if diagnostic.returncode == 2 and "BASELINE RISK REPRODUCED:" in diagnostic.stdout:
            item["held_frame_diagnostic"] = "BASELINE_RISK_REPRODUCED_NOT_A_PASS"
        elif diagnostic.returncode == 0:
            item["held_frame_diagnostic"] = "RISK_NOT_REPRODUCED"
        else:
            item["held_frame_diagnostic"] = "ERROR"
            status = 1
    after = {p.relative_to(ROOT).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
             for p in production}
    results["production_unchanged_during_run"] = after == hashes
    if after != hashes:
        print("Production inputs changed concurrently; rerun against a stable snapshot.")
        status = 1
    results["runner_exit"] = status
    (OUT / "results.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    print("Results:", OUT / "results.json")
    print("A successful runner exit only means the regression cases passed; inspect the separate baseline diagnostic.")
    return status


if __name__ == "__main__":
    sys.exit(main())
