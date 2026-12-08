"""Windows: syntax-only with installed toolchains and an existing .pio dependency/config tree. No PIO run."""
import argparse
from pathlib import Path
import subprocess

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--cores', type=Path, default=Path('C:/bobo-build'))
p.add_argument('--pio', type=Path, required=True, help='existing .pio with libdeps and Plus build config')
a = p.parse_args()
root = Path(__file__).resolve().parents[2]
for tool, chip, env, pkg, cc in [
    ('platformio', 'esp32s3', 'metalio_eink4', 'toolchain-xtensa-esp-elf', 'xtensa-esp32s3-elf'),
    ('pio31', 'esp32s31', 'metalio_eink4plus', 'toolchain-riscv32-esp', 'riscv32-esp-elf'),
]:
    pkgs = a.cores.resolve() / tool / 'packages'
    ar = pkgs / 'framework-arduinoespressif32'
    sdk = pkgs / 'framework-arduinoespressif32-libs' / chip
    deps = a.pio.resolve() / 'libdeps' / env
    cfg = sdk / 'dio_opi/include' if chip == 'esp32s3' else a.pio.resolve() / 'build' / env / 'config'
    flags = sdk / 'flags'
    cmd = [pkgs / pkg / 'bin' / (cc + '-g++'), '@' + (flags / 'cpp_flags').as_posix(),
           '@' + (flags / 'defines').as_posix(), '-I' + cfg.as_posix(), '-iprefix',
           (sdk / 'include').as_posix() + '/', '@' + (flags / 'includes').as_posix(),
           '-std=gnu++2a', '-fno-exceptions', '-Os', '-fsyntax-only', '-DESP32', '-DARDUINO=10819',
           '-DARDUINO_ARCH_ESP32', '-DBOARD_HAS_PSRAM', '-DFREEINK_DEVICE_' + env.upper() + '=1',
           '-DDESTRUCTOR_CLOSES_FILE=1', '-DUSE_UTF8_LONG_NAMES=1']
    inc = [root / 'src', root / 'lib/hal', root / 'lib/CryptoPsa', ar / 'cores/esp32', ar / 'variants' / chip,
           *ar.glob('libraries/*/src'), deps / 'SdFat/src', deps / 'ArduinoJson/src']
    subprocess.run(cmd + ['-I' + path.as_posix() for path in inc if path.exists()] +
                   ['src/media/EpisodeDownload.cpp', 'src/media/EpisodeCache.cpp'], cwd=root, check=True)
    print('PASS syntax-only', chip, flush=True)
