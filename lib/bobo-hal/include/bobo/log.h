// bobo-hal: logging without Arduino.h.
//
// These are the LOG_ERR / LOG_INF / LOG_DBG macros BoBo has always used (moved here unchanged from
// lib/Logging/Logging.h, which now includes this header and only adds the Arduino serial shim).
// Compile-time levels, exactly as before:
//   ENABLE_SERIAL_LOG undefined -> every LOG_* expands to nothing.
//   LOG_LEVEL 0 = ERR only, 1 = ERR + INF (release builds), 2 = ERR + INF + DBG (dev builds); default 0.
// A disabled level expands to nothing, so its arguments are not even evaluated.
//
// `format` must be a string literal (the newline is appended at compile time).
// The backend provides logPrintf(): ESP32 = lib/Logging/Logging.cpp ("[ms] [LVL] [origin] message" on the
// USB serial console plus the RTC ring buffer used by crash reports).
#pragma once

#ifndef LOG_LEVEL
#define LOG_LEVEL 0
#endif

void logPrintf(const char* level, const char* origin, const char* format, ...);

#ifdef ENABLE_SERIAL_LOG
#if LOG_LEVEL >= 0
#define LOG_ERR(origin, format, ...) logPrintf("ERR", origin, format "\n", ##__VA_ARGS__)
#else
#define LOG_ERR(origin, format, ...)
#endif

#if LOG_LEVEL >= 1
#define LOG_INF(origin, format, ...) logPrintf("INF", origin, format "\n", ##__VA_ARGS__)
#else
#define LOG_INF(origin, format, ...)
#endif

#if LOG_LEVEL >= 2
#define LOG_DBG(origin, format, ...) logPrintf("DBG", origin, format "\n", ##__VA_ARGS__)
#else
#define LOG_DBG(origin, format, ...)
#endif
#else
#define LOG_DBG(origin, format, ...)
#define LOG_ERR(origin, format, ...)
#define LOG_INF(origin, format, ...)
#endif

// bobo-hal spellings (same expansion and gating). BoBo has no separate warning level: a warning is
// logged at the INF gate with the tag "WRN".
#define BOBO_LOGE(tag, format, ...) LOG_ERR(tag, format, ##__VA_ARGS__)
#define BOBO_LOGI(tag, format, ...) LOG_INF(tag, format, ##__VA_ARGS__)
#define BOBO_LOGD(tag, format, ...) LOG_DBG(tag, format, ##__VA_ARGS__)
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 1
#define BOBO_LOGW(tag, format, ...) logPrintf("WRN", tag, format "\n", ##__VA_ARGS__)
#else
#define BOBO_LOGW(tag, format, ...)
#endif
