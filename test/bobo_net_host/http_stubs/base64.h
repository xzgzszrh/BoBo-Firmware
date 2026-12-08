#pragma once
#include <Arduino.h>

#include <string>

struct base64 {
  static String encode(const char* in) {
    static const char* k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    const size_t n = std::strlen(in);
    for (size_t i = 0; i < n; i += 3) {
      uint32_t v = static_cast<uint8_t>(in[i]) << 16;
      if (i + 1 < n) v |= static_cast<uint8_t>(in[i + 1]) << 8;
      if (i + 2 < n) v |= static_cast<uint8_t>(in[i + 2]);
      out += k[(v >> 18) & 63];
      out += k[(v >> 12) & 63];
      out += i + 1 < n ? k[(v >> 6) & 63] : '=';
      out += i + 2 < n ? k[v & 63] : '=';
    }
    return String(out);
  }
};
