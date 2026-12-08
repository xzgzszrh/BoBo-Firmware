#pragma once
#include <cstdio>
#define LOG_ERR(tag,fmt,...) std::fprintf(stderr, fmt "\n", ##__VA_ARGS__)
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
