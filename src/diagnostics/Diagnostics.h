#pragma once

#include <ArduinoJson.h>

#include "SupportPolicy.h"

namespace support {
void record(Event event);
void snapshot(JsonObject root);
// Boot/session-only switch, never writable by USB commands or persisted on SD.
void setUsbEnabled(bool enabled);
bool usbEnabled();
void setUiActive(bool active);
bool uiActive();
void requestUsbSnapshot();
// Bounded, nonblocking output; called only outside the exclusive USB Drive loop.
void pumpUsb();
void stopUsb();
}  // namespace support
