#pragma once

// Capture every level; these tests must not pass by compiling logging out.
void privacyTestLog(const char* origin, const char* format, ...) __attribute__((format(printf, 2, 3)));
#define LOG_ERR(origin, ...) privacyTestLog(origin, __VA_ARGS__)
#define LOG_INF(origin, ...) privacyTestLog(origin, __VA_ARGS__)
#define LOG_DBG(origin, ...) privacyTestLog(origin, __VA_ARGS__)
