#pragma once

// 设置 › 显示与锁屏 › 超省电模式 (SETTINGS.powerSaver): everything gives way to reading time. The front light is never
// touched (on, off, brightness and warmth stay the user's).
//
// Shared part, both platforms:
//   - no network: NetworkStartup reads the setting itself - leases are held but never joined, background work stops
//     (backgroundAllowed() false), 一直连接 lets go, and the radio's task takes Wi-Fi and the 4G link down. Only the
//     Wi-Fi picker (a user explicitly joining) still drives the radio; its linger ends with the radio off again.
//     A user's request it refuses (and the picker opening) asks 您已开启超省电模式 (PowerSaverPromptActivity):
//     临时允许 lets foreground requests join until the next lock or sleep (power/SaverPermit.h); 去设置 opens
//     设置 › 显示与锁屏. Background work and 一直连接 stay off either way.
//   - Bluetooth audio off: a headset session or the speaker mode ends, a scan stops (boards with the module).
// Platform part (reads SETTINGS.powerSaver on its own):
//   - SiFli (bobo-sifli app/power_sifli.cpp, hal/sifli/power_backend.cpp): DEEP sleep between page turns instead of
//     LIGHT, 48 MHz while idle (240 MHz for the page a key or tap asks for), fewer loop and battery wakes.
//   - ESP32: nothing more yet (the CPU already drops to 80 MHz when idle; automatic light sleep is BOBO_PM_LIGHT_SLEEP,
//     off - docs/firmware/ESP-BATTERY-LIFE.md).
// Turning it off resumes the leases still held (NetworkStartup::tick) and the keep lease (main loop).
namespace powersaver {

// Main loop, every pass (cheap): applies a change of the setting once.
void tick();
bool on();

}  // namespace powersaver
