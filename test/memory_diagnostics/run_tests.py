#!/usr/bin/env python3
"""Compile the production HAL against capability-checking host heap stubs."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent


def main():
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    with tempfile.TemporaryDirectory(prefix="bobo-memory-tests-") as temp:
        binary = Path(temp) / "heap-stats-test"
        subprocess.run(compiler + [
            "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fno-exceptions", "-fno-rtti",
            "-I", str(HERE / "stubs"), "-I", str(ROOT / "lib/hal"),
            # bobo-hal on the PC: HalMemory calls bobo::mem, BoboMemDoubles.cpp routes it to the doubles.
            "-I", str(ROOT / "lib/bobo-hal/include"), "-I", str(ROOT / "lib/bobo-hal/host"),
            str(ROOT / "lib/hal/HalMemory.cpp"), str(HERE / "HeapStatsTest.cpp"), str(HERE / "BoboMemDoubles.cpp"),
            "-o", str(binary),
        ], check=True)
        subprocess.run([str(binary)], check=True)
    source = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    block = source[source.index("// The ROM console"):source.index("bool syntheticUserActivity")]
    assert "HalMemory::getInternal8BitHeap()" in block
    assert "loop_stack_hwm=%u" in block
    assert "uxTaskGetStackHighWaterMark(nullptr)" in block or "bobo::os::stack_low_water(nullptr)" in block
    assert block.count("region_min_sum=%zu") == 2
    assert "millis() - lastMemPrint >= 10000" in block
    assert "Min Free:" not in block
    assert "HalHaptics::reportDiagnostics();" in block
    print("PASS: 10-second diagnostics label region minima and sample only the current task stack")


if __name__ == "__main__":
    main()
