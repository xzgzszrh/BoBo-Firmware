"""Run the firmware loop's button path with real routing, playback view and deferred settings writer."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[1]
src = root / 'src'
stubs = root / 'test/haptics/stubs'
main = (src / 'main.cpp').read_text(encoding='utf-8')
usb = (src / 'activities/network/UsbDriveActivity.cpp').read_text(encoding='utf-8')


def function(text, signature):
    body = text.split(signature, 1)[1]
    return body[body.index('{') + 1:body.index('\n}')]


# The TX/USB reboot must not share the normal restart's SD flush. A sleep which
# triggers an onExit restart must not retry a failed flush inside that restart.
sleep = function(main, 'void enterDeepSleep(')
# The card's deep-sleep stop, before or after the bobo::storage migration.
card_sleep = next(s for s in ('bobo::storage::prepareForDeepSleep()', 'Storage.prepareForDeepSleep()') if s in sleep)
assert sleep.index('playbackButtonPrefs::flush()') < sleep.index('deepSleepInProgress = true') < sleep.index(card_sleep)
restart = function(main, 'static void silentRestartTo(')
# The reboot, before or after the bobo::sys migration.
reboot = next(s for s in ('bobo::sys::restart();', 'ESP.restart();') if s in restart)
assert restart.index('if (deepSleepInProgress) return;') < restart.index('playbackButtonPrefs::flush()') < restart.index(reboot)
assert 'playbackButtonPrefs' not in function(main, 'void restartToHomeAfterStorageHandoff()')
loop = function(main, 'void loop()')
assert 'mappedInputManager.update(' not in loop and 'gpio.update()' not in loop
assert loop.count('updateWithPlaybackButtons(') == 1
# A normal activity loop can *enter* USB. No trailing filesystem ticks in that pass either.
after_activity = loop.rsplit('activityManager.loop();', 1)[1]
assert after_activity.index('if (activityManager.requiresExclusiveStorageLoop()) return;') < after_activity.index('WeReadDownloads::tick();')

with tempfile.TemporaryDirectory(prefix='bobo-button-prefs-') as tmp:
    t = Path(tmp)
    # Compile the actual routing and early-return boundary, not a second loop
    # implemented in the test. Omit unrelated board setup and UI/network work.
    # The shared Confirm/Power call that opens the pass, before or after the bobo::input migration.
    shared = next(s for s in ('bobo::input::setSharedConfirmPowerShortPressEmitsPower',
                              'gpio.setSharedConfirmPowerShortPressEmitsPower') if s in loop)
    start = loop.index(';', loop.index(shared)) + 1
    (t / 'button_loop.inc').write_text(loop[start:loop.index('voice::playbackFocus::tick();')], encoding='utf-8')
    enter = function(usb, 'void UsbDriveActivity::onEnter()')
    (t / 'handoff.inc').write_text(enter.split('media::catalog::stopCardUse();', 1)[1], encoding='utf-8')
    for name in ('MappedInputManager.cpp', 'MappedInputManager.h'):
        shutil.copy(src / name, t)
    (t / 'HalGPIO.h').write_text('''#pragma once
#define HalGPIO BaseGPIO
#include "haptics/stubs/HalGPIO.h"
#undef HalGPIO
struct HalGPIO : BaseGPIO {
  unsigned scans = 0;
  void update() { ++scans; }
  SourceFrame buttonSources() const {
    return {uint8_t((keys[BTN_UP] << BTN_UP) | (keys[BTN_DOWN] << BTN_DOWN)), 0, 0, true, true, false, false};
  }
};
''')
    (t / 'CrossPointSettings.h').write_text('''#pragma once
#include "haptics/stubs/CrossPointSettings.h"
#undef SETTINGS
struct VolumeSettings : CrossPointSettings { bool saveToFile() const; };
inline VolumeSettings volumeSettings;
#define SETTINGS volumeSettings
''')
    (t / 'HalStorage.h').write_text('#pragma once\nstruct TestCard { bool ready() const; bool beginUsbDrive(); }; inline TestCard Storage;\n')
    (t / 'freertos').mkdir()
    (t / 'freertos/FreeRTOS.h').write_text('using portMUX_TYPE = int; constexpr int portMUX_INITIALIZER_UNLOCKED = 0;\ninline void portENTER_CRITICAL(int*) {} inline void portEXIT_CRITICAL(int*) {}\n')
    exe = t / 'prefs'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                    *[f'-I{p}' for p in (t, stubs, root / 'test', root / 'lib/hal', src, root / 'lib/bobo-hal/include',
                                          root / 'lib/bobo-hal/host')],
                    t / 'MappedInputManager.cpp', src / 'services/ButtonService.cpp', src / 'audio/LocalPlaybackView.cpp',
                    src / 'util/PlaybackButtonPrefs.cpp', here / 'playback_prefs_test.cpp', '-o', exe], check=True)
    subprocess.run([exe], check=True)
