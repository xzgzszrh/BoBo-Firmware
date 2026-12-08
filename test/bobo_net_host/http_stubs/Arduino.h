// test/bobo_net_host http: the Arduino surface SecureHttpClient touches - a virtual clock (delay() advances it
// at once; a hook sees every step), String, IPAddress.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

inline unsigned long& fakeNow() {
  static unsigned long now = 0;
  return now;
}
inline std::function<void(unsigned long)>& delayHook() {
  static std::function<void(unsigned long)> hook;
  return hook;
}
inline unsigned long millis() { return fakeNow(); }
inline void delay(unsigned long ms) {
  fakeNow() += ms;
  if (delayHook()) delayHook()(fakeNow());
}
namespace bobo::time {  // bobo::time: this fake clock
inline unsigned long millis() { return ::millis(); }
inline void delay(uint32_t ms) { ::delay(ms); }
}  // namespace bobo::time

class String {
 public:
  String(const char* s = "") : s_(s) {}
  String(std::string s) : s_(std::move(s)) {}
  const char* c_str() const { return s_.c_str(); }

 private:
  std::string s_;
};

class IPAddress {};
