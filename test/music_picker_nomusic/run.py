#!/usr/bin/env python3
"""INT regression host test (Linux/WSL g++, ASan/UBSan): python3 test/music_picker_nomusic/run.py

Runs the real system player picker (src/apps/OfficialMusicPicker.cpp) on app-sdk/apps/music/tools/
picker_fixture.h, whose HalFile::close() asserts like the real one (lib/hal/HalStorage.cpp), with
/Music missing, empty and two pages long, for both board targets. No board, network or build.lock.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
UI_TEST = ROOT / 'test/s4_media_ui'
FIXTURE = ROOT / 'app-sdk/apps/music/tools'
sys.path.insert(0, str(UI_TEST))
import host_i18n  # noqa: E402


def main():
    with tempfile.TemporaryDirectory(prefix='int-picker-') as temp:
        out = Path(temp)
        i18n = host_i18n.sources(out)
        for shim in ('HalStorage.h', 'Memory.h', 'activities/Activity.h', 'components/UITheme.h', 'fontIds.h',
                     'Arduino.h'):  # OfficialMusicPicker.cpp names Arduino.h (millis) itself
            p = out / shim
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text('#include "picker_fixture.h"\n')
        (out / 'sdkconfig.h').touch()
        src = ROOT / 'src'
        for target, macro in [('s3', 'ESP32S3'), ('s31', 'ESP32S31')]:
            binary = out / ('test-' + target)
            subprocess.run(['g++', '-std=c++17', '-g', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer',
                            '-DCONFIG_IDF_TARGET_' + macro + '=1', '-I', out, '-I', FIXTURE, '-I', UI_TEST,
                            '-I', src, '-I', ROOT / 'lib/bobo-hal/include', '-I', ROOT / 'lib/bobo-hal/host',
                        *i18n, HERE / 'nomusic_test.cpp', src / 'apps/OfficialMusicImage.cpp',
                            src / 'apps/OfficialMusicPicker.cpp', src / 'services/PlaybackService.cpp',
                            src / 'audio/LocalDecoder.cpp', '-o', binary], check=True)
            subprocess.run([binary], check=True)
            print(target, 'ok', flush=True)


if __name__ == '__main__':
    main()
