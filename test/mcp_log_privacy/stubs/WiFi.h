#pragma once

constexpr int WL_CONNECTED = 3;
struct TestWiFi {
  int result = WL_CONNECTED;
  int status() const { return result; }
};
extern TestWiFi WiFi;
