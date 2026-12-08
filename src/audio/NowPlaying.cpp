#include "NowPlaying.h"

#include <cstring>

// BOBO_DEV_TOOLS (platformio.ini): 1 in the development envs, 0 in *-gh_release / *-gh_release_rc.
#ifndef BOBO_DEV_TOOLS
#define BOBO_DEV_TOOLS 1
#endif

#if BOBO_DEV_TOOLS
#include <chrono>
#include <cstdlib>
#include <new>
#endif

// The stub: no playback service is wired in yet (S4 owns it), so there is never a session. The
// development builds keep one stand-in session on the heap (allocated by the first CMD:NP:SET, so
// it costs no static RAM) to put the card on screen.

namespace nowplaying {

#if !BOBO_DEV_TOOLS

bool snapshot(Snapshot& out) {
  out = Snapshot{};
  return false;
}
uint32_t revision() { return 0; }
bool control(Command) { return false; }
bool devCommand(const char*) { return false; }

#else

namespace {

struct DevSession {
  Snapshot snap;           // state None = no session
  uint32_t baseMs = 0;     // position at sinceMs
  uint64_t sinceMs = 0;    // clock when Playing began or the position was set
  uint32_t revision = 0;   // never reused within a boot
};
DevSession* dev = nullptr;

uint64_t nowMs() {
  return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count());
}

DevSession* devSession() {
  if (!dev) dev = new (std::nothrow) DevSession();
  return dev;
}

// The audible position now: advances while playing, stops at the end of a known duration.
uint32_t position(const DevSession& s) {
  uint64_t pos = s.baseMs;
  if (s.snap.state == State::Playing) pos += nowMs() - s.sinceMs;
  if (s.snap.durationMs && pos > s.snap.durationMs) pos = s.snap.durationMs;
  return static_cast<uint32_t>(pos);
}

void seek(DevSession& s, const int64_t ms) {
  int64_t next = ms < 0 ? 0 : ms;
  if (s.snap.durationMs && next > s.snap.durationMs) next = s.snap.durationMs;
  s.baseMs = static_cast<uint32_t>(next);
  s.sinceMs = nowMs();
}

// Copies at most cap - 1 bytes of [text, text + len), backing off to a UTF-8 character boundary.
void copyText(char* out, const size_t cap, const char* text, size_t len) {
  if (len >= cap) {
    len = cap - 1;
    while (len > 0 && (static_cast<unsigned char>(text[len]) & 0xC0) == 0x80) --len;
  }
  memcpy(out, text, len);
  out[len] = 0;
}

// The next '|'-separated field of *p (advancing *p past it) into out.
void field(const char*& p, char* out, const size_t cap) {
  const char* end = strchr(p, '|');
  const size_t len = end ? static_cast<size_t>(end - p) : strlen(p);
  copyText(out, cap, p, len);
  p += len + (end ? 1 : 0);
}

// SET:<music|radio|podcast>|<playing|paused>|<position s>|<duration s, 0 = live>|<speaker|headset>|<title>|
//     <subtitle>[|<owner app id>]
bool set(const char* arg) {
  DevSession* s = devSession();
  if (!s) return false;
  char source[12], state[12], pos[12], dur[12], route[12];
  const char* p = arg;
  field(p, source, sizeof(source));
  field(p, state, sizeof(state));
  field(p, pos, sizeof(pos));
  field(p, dur, sizeof(dur));
  field(p, route, sizeof(route));
  Snapshot next;
  if (!strcmp(source, "music")) next.source = Source::Music;
  else if (!strcmp(source, "radio")) next.source = Source::Radio;
  else if (!strcmp(source, "podcast")) next.source = Source::Podcast;
  else return false;
  if (!strcmp(state, "playing")) next.state = State::Playing;
  else if (!strcmp(state, "paused")) next.state = State::Paused;
  else return false;
  if (!strcmp(route, "speaker")) next.route = Route::Speaker;
  else if (!strcmp(route, "headset")) next.route = Route::Headset;
  else return false;
  field(p, next.title, sizeof(next.title));
  field(p, next.subtitle, sizeof(next.subtitle));
  field(p, next.ownerApp, sizeof(next.ownerApp));
  next.durationMs = static_cast<uint32_t>(strtoul(dur, nullptr, 10)) * 1000;
  next.revision = ++s->revision;
  s->snap = next;
  seek(*s, static_cast<int64_t>(strtoul(pos, nullptr, 10)) * 1000);
  return true;
}

}  // namespace

bool snapshot(Snapshot& out) {
  if (!dev || dev->snap.state == State::None) {
    out = Snapshot{};
    return false;
  }
  out = dev->snap;
  out.positionMs = position(*dev);
  return true;
}

uint32_t revision() { return dev ? dev->revision : 0; }

bool control(const Command command) {
  if (!dev || dev->snap.state == State::None) return false;
  DevSession& s = *dev;
  const uint32_t at = position(s);
  switch (command) {
    case Command::TogglePlay:
      s.snap.state = s.snap.state == State::Playing ? State::Paused : State::Playing;
      seek(s, at);
      break;
    case Command::Previous:
    case Command::Next:
      if (s.snap.source == Source::Podcast) return false;
      seek(s, 0);
      break;
    case Command::SkipBack:
    case Command::SkipForward:
      if (s.snap.source != Source::Podcast) return false;
      seek(s, static_cast<int64_t>(at) + (command == Command::SkipBack ? -static_cast<int64_t>(kSkipBackMs)
                                                                         : static_cast<int64_t>(kSkipForwardMs)));
      break;
  }
  s.snap.revision = ++s.revision;
  return true;
}

// NP:SET:...   a stand-in session (see set())
// NP:CLEAR     no session
// NP:STATE     nothing (the caller prints the snapshot)
bool devCommand(const char* arg) {
  if (!strncmp(arg, "SET:", 4)) return set(arg + 4);
  if (!strcmp(arg, "STATE")) return true;
  if (!strcmp(arg, "CLEAR")) {
    if (dev) {
      dev->snap = Snapshot{};
      ++dev->revision;
    }
    return true;
  }
  return false;
}

#endif  // BOBO_DEV_TOOLS

}  // namespace nowplaying
