#pragma once
// Host double: bobo-hal logging to stderr.
#include <cstdio>

#define FROST_STUB_LOG(level, origin, format, ...) \
  std::fprintf(stderr, "[%s] %s: " format "\n", level, origin, ##__VA_ARGS__)
#define LOG_ERR(origin, format, ...) FROST_STUB_LOG("ERR", origin, format, ##__VA_ARGS__)
#define LOG_INF(origin, format, ...) FROST_STUB_LOG("INF", origin, format, ##__VA_ARGS__)
#define LOG_DBG(origin, format, ...) FROST_STUB_LOG("DBG", origin, format, ##__VA_ARGS__)
