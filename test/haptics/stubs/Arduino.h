#pragma once
#include <cstdint>
inline uint32_t fakeNow = 0;
inline uint32_t millis() { return fakeNow; }
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
