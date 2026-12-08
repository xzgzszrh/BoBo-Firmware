"""Read existing S3/S31 toolchains and Plus generated sdkconfig; no PIO, locks, downloads or build outputs."""
import argparse
from pathlib import Path
import subprocess

root = Path(__file__).resolve().parents[2]
p = argparse.ArgumentParser()
p.add_argument('--cores', type=Path, default=Path('C:/bobo-build'))
p.add_argument('--plus-config', type=Path, required=True, help='existing Plus build config/ containing sdkconfig.h')
a = p.parse_args()
for core, chip, package, cc, board in (
    ('platformio', 'esp32s3', 'toolchain-xtensa-esp-elf', 'xtensa-esp32s3-elf', 'METALIO_EINK4'),
    ('pio31', 'esp32s31', 'toolchain-riscv32-esp', 'riscv32-esp-elf', 'METALIO_EINK4PLUS'),
):
    pkg = a.cores / core / 'packages'
    sdk = pkg / 'framework-arduinoespressif32-libs' / chip
    cfg = sdk / 'dio_opi/include' if chip == 'esp32s3' else a.plus_config.resolve()
    assert (cfg / 'sdkconfig.h').is_file()
    flags = sdk / 'flags'
    subprocess.run([pkg / package / 'bin' / (cc + '-g++'), '@' + (flags / 'cpp_flags').as_posix(),
                    '@' + (flags / 'defines').as_posix(), '-I' + cfg.as_posix(), '-iprefix',
                    (sdk / 'include').as_posix() + '/', '@' + (flags / 'includes').as_posix(),
                    '-std=gnu++2a', '-fno-exceptions', '-Os', '-Wall', '-Wextra', '-fsyntax-only',
                    '-DFREEINK_DEVICE_' + board + '=1', '-Isrc', '-Ilib/TrustedTime',
                    'src/media/RadioProtocol.cpp', 'src/media/RadioWire.cpp', 'src/media/RadioStream.cpp',
                    'src/media/RadioPcmPipe.cpp', '-x', 'c++', '-'], cwd=root, check=True,
                   input=b'''#include <esp_tls.h>
#include <mbedtls/ssl.h>
#if !CONFIG_ESP_TLS_USING_MBEDTLS || !CONFIG_MBEDTLS_CERTIFICATE_BUNDLE || !defined(MBEDTLS_SSL_KEEP_PEER_CERTIFICATE)
#error RadioWire would fail closed on this config; this is not a check of its active TLS code path
#endif
''')
    print(chip, 'radio translation units OK', flush=True)
