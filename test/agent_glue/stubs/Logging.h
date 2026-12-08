#pragma once
#include <cstdio>
#define LOG_ERR(tag, ...)                \
  do {                                   \
    std::fprintf(stderr, "[%s] ", tag);  \
    std::fprintf(stderr, __VA_ARGS__);   \
    std::fputc('\n', stderr);            \
  } while (0)
#define LOG_INF(tag, ...) LOG_ERR(tag, __VA_ARGS__)
#define LOG_DBG(tag, ...) ((void)0)
