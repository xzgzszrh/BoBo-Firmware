#pragma once
#define LOG_DBG(...) ((void)0)
inline void hapticTestLog(const char*, const char*, ...) {}
#define LOG_INF(...) hapticTestLog(__VA_ARGS__)
