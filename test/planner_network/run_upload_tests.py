"""Host regressions for 闪念胶囊 uploads: voice::capsule (CapsuleQueue.cpp), the planner upload job
(Planner.cpp) and bobocloud::uploadOnce/plannerUpload (extracted verbatim from BoBoCloud.cpp), over an
in-memory SD card (UploadSdStub.h) and a scripted mcp::httpStreamBody. No firmware build, device or
network. run_tests.py calls run(); alone: python3 test/planner_network/run_upload_tests.py
"""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SCENARIOS = ["stream", "ref", "replay-401", "cancel", "statuses", "backoff", "single", "parts", "pending", "gates",
             "planner", "noalloc"]
SOURCES = ["NetworkStartup.cpp", "NetworkStartup.h", "planner/Planner.cpp", "planner/Planner.h", "util/PsramJson.h",
           "ai/CapsuleQueue.cpp", "ai/CapsuleQueue.h", "ai/CapsuleRecorder.h", "network/BoBoCloud.h", "mcp/McpHttp.h",
           "activities/reader/WeReadStreamer.h"]
VOICE_ASSISTANT = """#pragma once
namespace voice {
struct VoiceAssistant {
  bool running() const;
};
VoiceAssistant& assistant();
}  // namespace voice
"""
CONSTANTS = re.compile(r"^constexpr [^\n=]*\b(?:APP_LOCK_WAIT_MS|UPLOAD_[A-Z_]+) = [^\n]*;[^\n]*$", re.M)


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def run(cxx, stubs, function):
    json = next(iter(ROOT.glob(".pio/libdeps/*/ArduinoJson/src/ArduinoJson.h")), None)
    if not json:
        raise SystemExit("Missing installed ArduinoJson dependency; no dependency was downloaded")
    with tempfile.TemporaryDirectory(prefix="capsule-upload-") as directory:
        work = Path(directory)
        shutil.copytree(json.parent, work / "ArduinoJson")
        for name, text in stubs.items():
            if name not in ("HalStorage.h", "network/BoBoCloud.h"):  # the real header / the SD stand-in
                write(work / name, text)
        write(work / "ai/VoiceAssistant.h", VOICE_ASSISTANT)
        shutil.copyfile(HERE / "Runtime.h", work / "Runtime.h")
        shutil.copyfile(HERE / "UploadSdStub.h", work / "HalStorage.h")
        shutil.copyfile(ROOT / "lib/Memory/Memory.h", work / "Memory.h")
        shutil.copyfile(ROOT / "lib/hal/HalMemory.h", work / "HalMemory.h")
        shutil.copyfile(ROOT / "lib/hal/SdPaths.h", work / "SdPaths.h")
        for name in SOURCES:
            (work / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / "src" / name, work / name)
        cloud = (ROOT / "src/network/BoBoCloud.cpp").read_text(encoding="utf-8")
        constants = CONSTANTS.findall(cloud)
        assert len(constants) == 5, constants
        write(work / "UploadFunctions.inc", "\n".join(constants) + "\n\n" + "\n\n".join(
            function(cloud, s) for s in ("bool lockWithin(", "int uploadOnce(", "int plannerUpload(")))
        exe = work / "upload-test"
        subprocess.run([cxx, "-std=c++20", "-fno-exceptions", "-fno-rtti", "-pthread", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-variable", "-DSIMULATOR", f"-I{work}", f"-I{work / 'ArduinoJson'}",
                        str(work / "NetworkStartup.cpp"), str(work / "planner/Planner.cpp"),
                        str(work / "ai/CapsuleQueue.cpp"), str(HERE / "check_upload.cpp"), "-o", str(exe)], check=True)
        for case in SCENARIOS:
            subprocess.run([str(exe), case], check=True, timeout=60)
            print(f"PASS upload/{case}", flush=True)
    return len(SCENARIOS)


if __name__ == "__main__":
    import run_tests

    count = run(os.environ.get("CXX", "c++"), run_tests.STUBS, run_tests.function)
    print(f"{count} capsule upload scenarios passed", flush=True)
