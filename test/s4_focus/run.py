"""Offline: python3 -B test/s4_focus/run.py [--tsan] (Linux or WSL). No firmware or device.

Link unmodified voice TUs against host ports, including the real queued media
executor. Extract the live panel action, not a second implementation of it.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from test_capsule_voice_key import method


def run():
    with tempfile.TemporaryDirectory(prefix="bobo-focus-") as tmp:
        d = Path(tmp)
        inc = d / "inc"
        # Neighbouring quoted includes in ai/ normally resolve to ESP headers.
        # Stage these exact production files next to the host's platform headers.
        ai = inc / "ai"
        ai.mkdir(parents=True)
        sources = []
        for unit in ("PlaybackFocus", "CapsuleRecorder", "VoiceAssistant"):
            for ext in ("cpp", "h"):
                file = ROOT / f"src/ai/{unit}.{ext}"
                shutil.copyfile(file, ai / file.name)
            sources.append(ai / f"{unit}.cpp")
        shutil.copyfile(ROOT / "src/ai/CapsuleQueue.h", ai / "CapsuleQueue.h")
        for header in """Arduino.h ArduinoJson.h DeviceSecret.h I18n.h Memory.h Logging.h
            esp_random.h esp_timer.h esp_heap_caps.h HalStorage.h SdPaths.h NetworkStartup.h
            ai/AiVoices.h ai/VoiceAudio.h ai/PsramTask.h ai/OpusCodec.h ai/VoiceTools.h
            mcp/McpHttp.h mcp/McpService.h network/BoBoCloud.h freertos/FreeRTOS.h
            freertos/idf_additions.h freertos/semphr.h freertos/task.h freertos/queue.h mbedtls/base64.h""".split():
            (inc / header).parent.mkdir(parents=True, exist_ok=True)
            (inc / header).touch()
        panel = (ROOT / "src/activities/util/FrontlightPanelActivity.cpp").read_text(encoding="utf-8")
        (inc / "panel_action.inc").write_text(method(panel, "void FrontlightPanelActivity::mediaAction("))
        cxx = [os.environ.get("CXX", "c++"), "-std=c++17", "-g", "-pthread", "-Wall", "-Wextra", "-Werror",
               "-fsanitize=" + ("thread" if "--tsan" in sys.argv else "address,undefined"),
               "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", "-no-pie",
               "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-I", inc, "-Isrc"]
        subprocess.run([*cxx, "-c", "src/audio/LocalDecoder.cpp", "-o", d / "decoder.o"], check=True, cwd=ROOT)
        subprocess.run([*cxx, "-include", HERE / "port.h", *sources, "src/ai/AudioUtil.cpp",
                        "src/services/PlaybackService.cpp", "src/audio/LocalMediaCatalog.cpp",
                        "src/audio/LocalPlayback.cpp", "src/audio/LocalPlaybackView.cpp", "src/audio/LocalPlaybackOutput.cpp",
                        d / "decoder.o", HERE / "handoff_test.cpp", "-o", d / "test"], check=True, cwd=ROOT)
        subprocess.run([d / "test", d / "sd", "test/s4_playback/tone.mp3"], cwd=ROOT, check=True, timeout=40)


if __name__ == "__main__":
    run()
