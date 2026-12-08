#pragma once

#include <stdint.h>

namespace halinputwait {
// Metalio: wait for an input IRQ. Returns false on timeout. If the IRQs could not
// be installed, supported() is false and the caller keeps its sampled fallback.
bool supported();
bool wait(uint32_t milliseconds);
}  // namespace halinputwait
