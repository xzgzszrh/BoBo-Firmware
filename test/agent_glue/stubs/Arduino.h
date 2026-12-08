#pragma once
#include <cstring>

#include "stubs.h"
inline uint32_t millis() { return glue::nowMs; }
