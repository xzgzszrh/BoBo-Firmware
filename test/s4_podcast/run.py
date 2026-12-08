"""Linux/WSL host: ARDUINOJSON_INCLUDE=/path/to/ArduinoJson/src python3 test/s4_podcast/run.py
Requires a C++17 compiler and the OpenSSL 3 runtime. No firmware build or device.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import sys

here = Path(__file__).resolve().parent
src = here.parents[1] / 'src'
ui_test = here.parent / 's4_media_ui'
sys.path.insert(0, str(ui_test))
import host_i18n

with tempfile.TemporaryDirectory(prefix='podcast-host-') as temp:
    shim = Path(temp)
    for name in ('Memory.h', 'HalMemory.h', 'HalStorage.h', 'CryptoPsa.h', 'esp_heap_caps.h',
                 'SdPaths.h', 'network/BoBoCloud.h', 'activities/Activity.h', 'components/UITheme.h',
                 'fontIds.h', 'freertos/FreeRTOS.h', 'freertos/task.h',
                 'Arduino.h'):  # OfficialMusicPicker.cpp names Arduino.h (millis) itself
        p = shim / name
        p.parent.mkdir(exist_ok=True)
        p.write_text('#include "fixture.h"\n')
    exe = shim / 'test'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror',
                    '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer',
                    '-I', shim, '-I', here, '-I', ui_test, '-I', os.environ['ARDUINOJSON_INCLUDE'], '-I', src,
                    '-I', src.parent / 'lib/bobo-hal/include', '-I', src.parent / 'lib/bobo-hal/host', here / 'bobo_hal_bridge.cpp',
                    *host_i18n.sources(shim),
                    src / 'apps/OfficialMusicPicker.cpp', src / 'activities/apps/PodcastActivity.cpp',
                    src / 'services/PlaybackService.cpp', src / 'media/PodcastLibrary.cpp', src / 'media/PodcastCard.cpp',
                    src / 'media/CatalogCard.cpp', src / 'media/PublicCatalog.cpp', src / 'media/PodcastWorker.cpp', here / 'host_test.cpp', '-l:libcrypto.so.3', '-o', exe], check=True)
    subprocess.run([exe], check=True)
