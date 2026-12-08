#pragma once
#ifndef FREEINK_CAP_HAPTIC
#define FREEINK_CAP_HAPTIC 1
#endif
#define FREEINK_CAP_TOUCH 1
// MappedInputManager::reservedAiKey: not a Metalio board here, so no reserved AI key - the mapping the
// S4 button suites were written against.
namespace BoardConfig {
inline bool isMetalioEInk4() { return false; }
inline bool isMetalioEInk4Plus() { return false; }
}  // namespace BoardConfig
