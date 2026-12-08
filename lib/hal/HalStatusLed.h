#pragma once

// The board's discrete RGB status LED (BoardConfig LedConfig::rgbPins; the JianShu Y1's
// common-anode LED on R GPIO5 / G GPIO2 / B GPIO4, a channel lit while its pin is low).
// The SDK keeps it dark outside the awake firmware: BoardConfig::holdPowerRails() turns it
// off first thing in setup() and releases the sleep hold, and
// PowerManager::powerDownRailsForSleep() holds it off through deep sleep and through a
// power-off that falls back to deep sleep on USB. This is the awake policy:
//   - USB power present: solid green, dim (5 kHz LEDC PWM, inverted for the common anode);
//   - otherwise off, with a short red blink every 10 s while the battery is below 10 %.
// Main loop only. Every call is a no-op on boards without such an LED.
namespace statusled {

// Once per input pass with that pass's VBUS sample (HalGPIO::update()).
void update(bool usbPresent);
// Off until the next boot (the deep-sleep / power-off path, before the SDK holds the pins).
void stop();

}  // namespace statusled
