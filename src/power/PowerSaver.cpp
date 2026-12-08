#include "PowerSaver.h"

#include <Logging.h>

#include <cstdint>

#include "CrossPointSettings.h"
#include "NetworkStartup.h"
#include "audio/BluetoothAudio.h"

namespace powersaver {
namespace {
int8_t applied = -1;  // the setting last applied (-1: none yet)
}  // namespace

bool on() { return SETTINGS.powerSaver != 0; }

void tick() {
  const int8_t want = SETTINGS.powerSaver ? 1 : 0;
  if (want == applied) return;
  const bool first = applied < 0;
  applied = want;
  if (!first) NetworkStartup::saverSettingChanged();  // a 临时允许 ends with the setting it answered
  if (!want) {
    if (!first) LOG_INF("PWR", "Ultra power saving off");
    return;
  }
  // The radio's task takes Wi-Fi and 4G down on its next pass (NetworkStartup reads the setting); ask it now.
  NetworkStartup::shutdown();
  if (bt::supported()) {
    if (bt::scanning()) bt::stopScan();
    switch (bt::mode()) {
      case bt::Mode::Headset:
        bt::disconnect();  // back to the local codec (mode 1)
        break;
      case bt::Mode::Speaker:
        bt::exitSpeaker();
        break;
      default:
        break;
    }
  }
  LOG_INF("PWR", "Ultra power saving on%s: no network, no Bluetooth audio", first ? " (at start)" : "");
}

}  // namespace powersaver
