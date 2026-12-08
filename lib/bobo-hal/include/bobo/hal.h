// bobo-hal: common definitions shared by every bobo-hal header.
//
// These headers define the interfaces; each backend (esp32/, host/) implements them.
//
// The backend is chosen by the build, never at run time. Each target puts exactly one backend directory
// on the include path, and that directory provides the <bobo_backend/...> headers the interface headers
// include:
//   ESP32-S3 / ESP32-S31 (PlatformIO): lib/bobo-hal/esp32 (library.json "srcDir", so PlatformIO exports it
//                                      as an include directory together with include/).
//   SiFli SF32LB57 (SCons):            the bobo-sifli hal backend directory.
// Nothing in bobo-hal uses virtual functions, function-pointer tables, std::function or a run-time
// platform switch.
#pragma once

#include <bobo_backend/config.h>

// Board capabilities every backend's config.h defines (0 or 1); shared code tests these, never a device name.
//   BOBO_NET_NO_MODEM_SLEEP  the Wi-Fi station runs without modem sleep
#ifndef BOBO_NET_NO_MODEM_SLEEP
#error "the bobo-hal backend's config.h must define BOBO_NET_NO_MODEM_SLEEP (0 or 1)"
#endif

// Interface functions a backend defines in its headers carry BOBO_INLINE. The ESP32 backend makes it
// always_inline: a converted call site then compiles to exactly the call it replaced, and a wrapper used
// inside IRAM / interrupt code is inlined there instead of being a call into flash.
#ifndef BOBO_INLINE
#define BOBO_INLINE inline
#endif
