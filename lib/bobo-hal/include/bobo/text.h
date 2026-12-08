// bobo-hal: the Arduino core's text and stream types that BoBo's shared code still names - String, Print,
// Printable, Stream (the UI / reader / business layers
// reach the platform only through bobo-hal). Shared code that needs them includes this header instead of
// <WString.h> / <Print.h>; the backend provides the types, unwrapped:
//   ESP32  Arduino-ESP32's own classes (<WString.h>, <Print.h>, which brings <Printable.h>): the same types, so a
//          converted file compiles to what it did.
//   SiFli  the platform port's String / Print / Printable / Stream (bobo-sifli shim/port), with the members the call
//          sites use (c_str(), length(), concat, write(uint8_t), write(const uint8_t*, size_t), print/printf ...).
//   Host   whatever stand-ins the test provides (<WString.h> / <Print.h> if it has them).
// Later cuts move the remaining uses to std::string and to a bobo::storage File reader/writer (the 52 files
// that still name String, the 21 that pass Print& / Stream&); this header is where
// the leftovers are visible meanwhile.
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/text.h>
