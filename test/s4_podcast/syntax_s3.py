"""Standalone ESP32-S3 syntax check, no PIO/build directory writes or firmware link.
Usage: python test/s4_podcast/syntax_s3.py CORE_DIR DEPS_DIR GENERATED_I18N_DIR
"""
from pathlib import Path
import subprocess
import sys

if len(sys.argv) != 4:
    sys.exit(__doc__)
root = Path(__file__).resolve().parents[2]
core, deps, i18n = (Path(s).resolve() for s in sys.argv[1:])
pkgs = core / 'packages'
compiler = pkgs / 'toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-g++'
if sys.platform == 'win32':
    compiler = compiler.with_suffix('.exe')
ar = pkgs / 'framework-arduinoespressif32'
sdk = pkgs / 'framework-arduinoespressif32-libs/esp32s3'
flags = sdk / 'flags'
cmd = [compiler, '@' + (flags / 'cpp_flags').as_posix(), '@' + (flags / 'defines').as_posix(),
       '-iprefix', (sdk / 'include').as_posix() + '/', '@' + (flags / 'includes').as_posix(),
       '-DESP32', '-DARDUINO=10819', '-DARDUINO_ARCH_ESP32', '-DBOARD_HAS_PSRAM', '-DFREEINK_DEVICE_METALIO_EINK4=1',
       '-DCORE_DEBUG_LEVEL=0', '-DDESTRUCTOR_CLOSES_FILE=1', '-DUSE_UTF8_LONG_NAMES=1',
       '-std=gnu++2a', '-Os', '-fno-exceptions', '-fsyntax-only']
paths = [sdk / 'qio_opi/include', ar / 'cores/esp32', ar / 'variants/esp32s3', root / 'src', i18n,
         *root.glob('lib/*'), *root.glob('lib/*/src'), *ar.glob('libraries/*/src'), *deps.glob('*/src'),
         *root.glob('freeink-sdk/libs/*/*/include'), *root.glob('freeink-sdk/libs/*/*/src')]
cmd.extend('-I' + p.as_posix() for p in paths if p.is_dir())
sources = ['media/PodcastLibrary.cpp', 'media/PodcastCard.cpp', 'media/PodcastWorker.cpp',
           'activities/apps/PodcastActivity.cpp', 'apps/OfficialMusicPicker.cpp']
print(subprocess.check_output([compiler, '--version'], text=True).splitlines()[0], flush=True)
subprocess.run(cmd + [root / 'src' / p for p in sources], check=True)
print('PASS ESP32-S3 -fsyntax-only:', ', '.join(sources))
