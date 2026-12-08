#pragma once
// Consume log arguments just as the real logger does; keep compiler warnings enabled.
inline void fontTestLog(const char*, const char*, ...) {}
#define LOG_ERR(...) fontTestLog(__VA_ARGS__)
#define LOG_INF(...) fontTestLog(__VA_ARGS__)
#define LOG_DBG(...) fontTestLog(__VA_ARGS__)
