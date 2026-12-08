#pragma once

#include <ArduinoJson.h>

#include <string>

// Values an app keeps for its tools and screens (tokens, server hosts, device
// lists): /.bobo/apps/<id>/state.json. Values are obfuscated with the
// device key like the other credentials on the SD card.
namespace apps {

// Plain key -> string object. False when the app has no state yet.
bool loadState(const std::string& id, JsonDocument& state);
bool saveState(const std::string& id, const JsonDocument& state);

bool getState(const std::string& id, const char* key, std::string& value);
// An empty value removes the key.
bool setState(const std::string& id, const char* key, const std::string& value);

}  // namespace apps
