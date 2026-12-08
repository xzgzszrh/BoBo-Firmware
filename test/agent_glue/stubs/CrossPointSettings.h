#pragma once
#include <cstdint>
struct CrossPointSettings {
  uint8_t aiVoiceRoute = 2;  // BoBo
};
inline CrossPointSettings testSettings;
#define SETTINGS testSettings
