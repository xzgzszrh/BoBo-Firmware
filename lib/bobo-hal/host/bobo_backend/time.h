// bobo-hal host backend for <bobo/time.h>: utcSeconds / setUtcSeconds and the Arduino-shaped clock are weak
// defaults in bobo_hal_host.cpp (see config.h); a test with a fake clock defines bobo::time::millis() etc. itself.
#pragma once

#include <cstdint>

namespace bobo::time {

unsigned long millis();
unsigned long micros();
void delay(uint32_t ms);
void delayMicroseconds(uint32_t us);

}  // namespace bobo::time
