#pragma once
#include <cstdint>
inline uint32_t millis(){return 0;}
namespace bobo::time { inline unsigned long millis() { return ::millis(); } }  // bobo::time: this fake clock
