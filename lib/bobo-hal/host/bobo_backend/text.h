// bobo-hal host backend for <bobo/text.h>: the test's own stand-ins, when it has them (PC unit tests that compile
// shared code naming String / Print bring their own <WString.h> / <Print.h> or define the classes elsewhere).
#pragma once

#if __has_include(<WString.h>)
#include <WString.h>
#endif
#if __has_include(<Print.h>)
#include <Print.h>
#endif
