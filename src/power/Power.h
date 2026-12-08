#pragma once

#include <cstdint>

class GfxRenderer;
class MappedInputManager;

// Power UX on top of HalPowerManager (lib/hal): the power key (lock on release,
// power off on a hold), the 已关机 screen and the PWR:* serial commands.
namespace power {

enum class KeyAction : uint8_t { None, Click, Lock, Off, Cancelled };

// The power key, every main-loop pass while it may act: released after at
// least lockMs it locks; held for 3 s (the vendor's kPowerLongPressMs) it
// powers off, with a 「松开锁屏 · 继续按住关机」 prompt from 1 s.
KeyAction pollKey(GfxRenderer& renderer, unsigned long lockMs);

// Replaces the screen with 已关机 (one full black-on-white refresh) right
// before a power-off.
void showOffScreen(GfxRenderer& renderer, MappedInputManager& input);

// CMD:PWR:<...> (debug/SerialCommands.cpp):
//   STAT        battery, charger, CPU, radio, rails, BT task and reset reason
//   KEY:<ms>    a power-key hold of <ms> (prompt from 1000): below 3000 a
//               lock, whose deep sleep wakes again after 10 s; from 3000 a
//               power-off, which may cut the power on USB too (then the
//               power key boots it)
//   OFFSCREEN   draws the 已关机 screen without powering off (GO_HOME leaves)
void serialCommand(const char* arg, GfxRenderer& renderer, MappedInputManager& input);

}  // namespace power
