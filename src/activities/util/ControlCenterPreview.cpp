#include "ControlCenterPreview.h"

#include <cstdlib>
#include <cstring>
#include <new>

// BOBO_DEV_TOOLS (platformio.ini): 1 in the development envs, 0 in *-gh_release / *-gh_release_rc.
#ifndef BOBO_DEV_TOOLS
#define BOBO_DEV_TOOLS 1
#endif

namespace ccpreview {

#if !BOBO_DEV_TOOLS

bool command(const char*) { return false; }
uint32_t revision() { return 0; }
const char* headset() { return nullptr; }
Notice notice(uint32_t&) { return Notice::Live; }

#else

namespace {
// On the heap from the first command: no static RAM beyond the pointer.
struct State {
  char headset[48] = {};
  Notice notice = Notice::Live;
  uint32_t pending = 0;
  uint32_t revision = 0;
};
State* state = nullptr;

State* get() {
  if (!state) state = new (std::nothrow) State();
  return state;
}
}  // namespace

bool command(const char* arg) {
  State* s = get();
  if (!s) return false;
  if (!strncmp(arg, "HEADSET:", 8)) {
    const char* name = arg + 8;
    if (!strcmp(name, "OFF")) name = "";
    size_t len = strlen(name);
    if (len >= sizeof(s->headset)) {
      len = sizeof(s->headset) - 1;
      while (len > 0 && (static_cast<unsigned char>(name[len]) & 0xC0) == 0x80) --len;  // UTF-8 boundary
    }
    memcpy(s->headset, name, len);
    s->headset[len] = 0;
  } else if (!strcmp(arg, "NOTICE:LOGIN")) {
    s->notice = Notice::Login;
  } else if (!strcmp(arg, "NOTICE:FAILED")) {
    s->notice = Notice::Failed;
  } else if (!strncmp(arg, "NOTICE:PENDING:", 15)) {
    s->notice = Notice::Pending;
    s->pending = static_cast<uint32_t>(strtoul(arg + 15, nullptr, 10));
  } else if (!strcmp(arg, "NOTICE:OFF")) {
    s->notice = Notice::Live;
  } else {
    return false;
  }
  ++s->revision;
  return true;
}

uint32_t revision() { return state ? state->revision : 0; }

const char* headset() { return state && state->headset[0] ? state->headset : nullptr; }

Notice notice(uint32_t& pending) {
  if (!state) return Notice::Live;
  pending = state->pending;
  return state->notice;
}

#endif  // BOBO_DEV_TOOLS

}  // namespace ccpreview
