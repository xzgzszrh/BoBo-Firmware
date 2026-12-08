#!/usr/bin/env python3
"""Offline regression against an installed, UNMODIFIED IDF 6.1 Log V1 source tree.

python3 test/mcp_log_privacy/run_idf_tests.py --idf-root /path/to/framework-espidf [--sanitize]
No downloads, networking, serial or hardware. Production code uses no vprintf hook;
the test-only sink capture makes otherwise private bytes observable to assertions.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shlex
import subprocess

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--idf-root", required=True, type=Path)
    parser.add_argument("--sanitize", action="store_true")
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"))
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    idf = args.idf_root.resolve()
    log = idf / "components/log"
    build = ROOT / "build/mcp-log-privacy" / ("real-idf-asan" if args.sanitize else "real-idf")
    build.mkdir(parents=True, exist_ok=True)
    include = ["-I", str(HERE / "idf_stubs"), "-I", str(log / "include"),
               "-I", str(idf / "components/esp_common/include"), "-I", str(ROOT / "src")]
    flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if args.sanitize else ["-O2"]
    common = ["-DESP_PLATFORM=1", "-Wall", "-Wextra", "-Werror"] + include + flags
    sources = ["src/log.c", "src/os/log_write.c", "src/log_level/log_level.c",
               "src/log_level/tag_log_level/tag_log_level.c",
               "src/log_level/tag_log_level/linked_list/log_linked_list.c",
               "src/log_level/tag_log_level/cache/log_binary_heap.c"]
    objects = []
    for index, relative in enumerate(sources):
        source = log / relative
        print(f"IDF input {relative}: sha256={hashlib.sha256(source.read_bytes()).hexdigest()}", flush=True)
        obj = build / f"idf-{index}.o"
        extra = ["-Dmalloc=privacyTestMalloc"] if source.name == "log_linked_list.c" else []
        # IDF's own GNU C source uses zero-length arrays and an unused config
        # parameter in Log V1. Keep warnings fatal, except that upstream parameter.
        command = shlex.split(args.cc) + ["-std=gnu17", "-Wno-unused-parameter"] + common + extra
        subprocess.run(command + ["-c", str(source), "-o", str(obj)], check=True)
        objects.append(obj)
    for index, source in enumerate([ROOT / "src/mcp/HttpLogPrivacy.cpp", HERE / "idf_log_privacy_test.cpp"]):
        obj = build / f"policy-{index}.o"
        subprocess.run(shlex.split(args.cxx) + ["-std=c++20", "-Wformat=2", "-fno-exceptions", "-fno-rtti"] +
                       common + ["-c", str(source), "-o", str(obj)], check=True)
        objects.append(obj)
    binary = build / "idf-log-privacy"
    subprocess.run(shlex.split(args.cxx) + flags + [str(obj) for obj in objects] + ["-pthread", "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
