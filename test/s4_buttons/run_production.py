"""Host smoke: real board InputManager + HAL + MappedInputManager + ButtonService.
Only hardware transports, rendering/settings, haptics and power are doubles.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[1]
src = root / 'src'
hw = root / 'freeink-sdk/libs/hardware'
im = hw / 'InputManager'
hal = root / 'lib/hal'
ui = root / 'test/haptics/stubs'

with tempfile.TemporaryDirectory(prefix='bobo-button-scan-') as temp:
    t = Path(temp)
    # Quoted firmware includes should find the unrelated UI double, not drag
    # in the storage/font/render stack. No source-level rewriting of methods.
    for file in (src / 'MappedInputManager.cpp', src / 'MappedInputManager.h', hal / 'HalGPIO.h'):
        shutil.copy(file, t)
    (t / 'HalPowerManager.h').write_text('struct PowerStub { void update() {} bool isCharging() const {return false;} }; inline PowerStub powerManager;\n')
    (t / 'PowerManager.h').write_text('')
    (t / 'esp_sleep.h').write_text('enum {ESP_RST_DEEPSLEEP=1, ESP_SLEEP_WAKEUP_GPIO, ESP_SLEEP_WAKEUP_EXT1, ESP_SLEEP_WAKEUP_UNDEFINED, ESP_RST_POWERON, ESP_RST_UNKNOWN}; inline int esp_sleep_get_wakeup_cause(){return 0;} inline int esp_reset_reason(){return 0;}\n')
    (t / 'esp_err.h').write_text('using esp_err_t=int;\n')
    flags = ['-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-DARDUINO_USB_CDC_ON_BOOT=1']
    # Current SDK configures ADC resolution in a runtime E39 branch (also compiled on Metalio).
    # The host has no ADC registers; keep its missing Arduino transport call local to this fixture.
    flags.append('-DanalogReadResolution(bits)=((void)(bits))')
    if os.environ.get('SANITIZE') == '1':
        flags += ['-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer']
    for board in ('METALIO_EINK4', 'METALIO_EINK4PLUS', 'JIANSHU_Y1', 'E39P1', 'E39P1_42'):
        fixture = 'physical_scan_test.cpp' if board.startswith('METALIO') else 'key_only_scan_test.cpp'
        exe = t / board
        subprocess.run([os.environ.get('CXX', 'c++'), *flags, f'-DFREEINK_DEVICE_{board}=1',
                        *[f'-I{p}' for p in (t, im / 'test/host/metalio_stubs', im / 'include',
                                             hw / 'BoardConfig/include', hw / 'BoardMetalioPlus/include', ui, src, hal,
                                             root / 'lib/bobo-hal/include', root / 'lib/bobo-hal/host')],
                        here / fixture, im / 'src/InputManager.cpp', hal / 'HalGPIO.cpp',
                        t / 'MappedInputManager.cpp', src / 'services/ButtonService.cpp', '-o', exe], check=True)
        subprocess.run([exe], check=True)
