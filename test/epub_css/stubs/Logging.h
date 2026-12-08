#pragma once
// lib/Logging without the Arduino serial shim: the LOG_* macros of <bobo/log.h>, enabled.
#ifndef ENABLE_SERIAL_LOG
#define ENABLE_SERIAL_LOG 1
#endif
#include <bobo/log.h>
