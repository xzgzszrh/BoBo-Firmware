#!/usr/bin/env python3
"""Offline host test (Linux/WSL g++). Pass --dist pointing at build.py --all output.
Verify actual stripped ELF pins, exercise firmware picker + service with host ports.
Does not compile firmware, talk to a board, edit the pins, or acquire build.lock.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
UI_TEST = ROOT / 'test/s4_media_ui'
sys.path.insert(0, str(UI_TEST))
import host_i18n


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--dist', type=Path, required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='official-music-') as temp:
        out = Path(temp)
        i18n = host_i18n.sources(out)
        music = HERE.parent / 'src'
        sdk = ROOT / 'app-sdk'
        used = {'bobo_screen_width', 'bobo_draw_header', 'bobo_line_height', 'bobo_clear', 'bobo_refresh',
                'bobo_fill_rect', 'bobo_draw_text', 'bobo_wait_event'}
        names = (s['name'] for s in json.loads((sdk / 'host_symbols.json').read_bytes())['symbols'])
        traps = out / 'traps.c'
        traps.write_text(''.join('void %s(void) { __builtin_trap(); }\n' % name for name in names
                                 if name.startswith('bobo_') and name not in used))
        launch = out / 'launch'
        subprocess.run(['gcc', '-std=gnu11', '-I', sdk / 'include', '-I', music, *sorted(music.rglob('*.c')),
                        HERE / 'launch_test.c', traps, '-Wl,--wrap=player_init', '-o', launch], check=True)
        subprocess.run([launch], check=True)
        for shim in ('HalStorage.h', 'Memory.h', 'activities/Activity.h', 'components/UITheme.h', 'fontIds.h',
                     'Arduino.h'):  # OfficialMusicPicker.cpp names Arduino.h (millis) itself
            p = out / shim
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text('#include "picker_fixture.h"\n')
        (out / 'sdkconfig.h').touch()
        for target, macro in [('s3', 'ESP32S3'), ('s31', 'ESP32S31')]:
            pack = args.dist / target / 'music'
            assert json.loads((pack / 'app.json').read_text())['api'] == 6
            digest = hashlib.sha256((pack / 'app.elf').read_bytes()).hexdigest()
            src = ROOT / 'src'
            binary = out / ('test-' + target)
            subprocess.run(['g++', '-std=c++17', '-g', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer',
                            '-DCONFIG_IDF_TARGET_' + macro + '=1', '-I', out, '-I', HERE, '-I', UI_TEST, '-I', src, '-I', ROOT / 'lib/bobo-hal/include',
                            '-I', ROOT / 'lib/bobo-hal/host', *i18n,
                            HERE / 'picker_test.cpp', src / 'apps/OfficialMusicImage.cpp',
                            src / 'apps/OfficialMusicPicker.cpp', src / 'services/PlaybackService.cpp',
                            src / 'audio/LocalDecoder.cpp', '-o', binary], check=True)
            subprocess.run([binary, digest], check=True)
            print(target, digest, flush=True)


if __name__ == '__main__':
    main()
