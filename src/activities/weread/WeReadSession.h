#pragma once

#include <cstdint>

// 微信读书 is a self-contained app: all reading happens inside it. The session
// is open while any screen of the app (its tabs, a book page, the reader) is on
// the activity stack. Outside it nothing of WeRead runs: no reading sync, no
// chapter streaming, no cover or community downloads, and the screens' retained
// caches are released. Inside it the AI assistant stays off.
namespace WeReadSession {

// Driven by ActivityManager after every navigation.
void enter();
void leave();
bool active();

// True when the internal heap is too fragmented to open the app well; the
// caller then restarts silently into it on a fresh heap.
bool needsFreshHeap();

// Logs the internal heap with a reason, e.g. "enter" / "leave".
void logHeap(const char* reason);

}  // namespace WeReadSession
