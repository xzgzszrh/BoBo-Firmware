"""Host regressions for CAPSULE-ASK: python3 test/capsule_ask/run_tests.py

Compiles check_capsule_ask.cpp with the production src/ai/CapsuleRecorder.h, src/ai/CapsuleUpload.h,
src/planner/Agenda.cpp and src/planner/Planner.h unchanged; <bobo/mem.h> (PsramJson.h's allocator) is a
plain-malloc stand-in. ArduinoJson is the project's installed dependency (.pio/libdeps/*/ArduinoJson).
Needs a host C++20 compiler (CXX, default c++). No firmware build, device or network; nothing is installed.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]

MEM = """#pragma once
#include <cstddef>
#include <cstdlib>
namespace bobo::mem {
enum : unsigned { Psram = 1, Byte = 2 };
inline void* alloc(size_t size, unsigned) { return std::malloc(size); }
inline void* realloc(void* p, size_t size, unsigned) { return std::realloc(p, size); }
inline void free(void* p) { std::free(p); }
}
"""


def main():
    cxx = os.environ.get("CXX", "c++")
    if not shutil.which(cxx):
        raise SystemExit(f"Missing host C++ compiler: {cxx}; no tools were installed")
    json = next(iter(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h")), None)
    if not json:
        raise SystemExit("Missing installed ArduinoJson dependency; no dependency was downloaded")
    with tempfile.TemporaryDirectory(prefix="capsule-ask-") as tmp:
        work = Path(tmp)
        (work / "bobo").mkdir()
        (work / "bobo/mem.h").write_text(MEM)
        exe = work / "capsule-ask"
        subprocess.run([cxx, "-std=c++20", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror",
                        f"-I{work}", f"-I{ROOT / 'src'}", f"-I{json.parent}",
                        str(ROOT / "src/planner/Agenda.cpp"), str(HERE / "check_capsule_ask.cpp"), "-o", str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
