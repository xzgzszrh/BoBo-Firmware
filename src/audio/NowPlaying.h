#pragma once

#include <cstddef>
#include <cstdint>

// Now playing: what the control center's now-playing card shows, and the transport keys it offers.
// A read-only snapshot plus a few controls; the session belongs to the system playback service
// (S4: PlaybackService::nowPlaying() and the ticketed
// systemControl(), which keep a session alive after its app exits). This header is the control
// center's side of that contract; until the service is
// wired in, the implementation is a stub without a session. Development builds can inject one for
// screenshots (CMD:NP:..., debug/SerialCommands.cpp); release builds compile that out.
//
// Portable: plain C++ types only. Call from the loop task (the control center copies the snapshot
// under its render lock).
namespace nowplaying {

enum class Source : uint8_t { Music, Radio, Podcast };
// None: no session, the card is hidden. Paused (including interrupted by the assistant) keeps the card.
enum class State : uint8_t { None, Playing, Paused };
// Where the audio actually goes now (the route the service got, not a board capability).
enum class Route : uint8_t { Speaker, Headset };

constexpr size_t kTextBytes = 64;   // UTF-8, NUL-terminated, cut on a character boundary
constexpr size_t kAppIdBytes = 32;

struct Snapshot {
  State state = State::None;
  Source source = Source::Music;
  Route route = Route::Speaker;
  // Changes whenever the session, the item, the state or the route changes - not with the position,
  // so a card can repaint on a track change at once and only every few seconds for the clock.
  uint32_t revision = 0;
  uint32_t positionMs = 0;  // audible position when the snapshot was taken
  uint32_t durationMs = 0;  // 0: live or unknown (radio) - no progress bar
  char title[kTextBytes] = {};      // track, episode or station
  char subtitle[kTextBytes] = {};   // artist and album, show, or programme
  char ownerApp[kAppIdBytes] = {};  // the app the session belongs to (the card opens it); "" none
};

// The current session; false (and out.state == None) when nothing is playing or paused.
bool snapshot(Snapshot& out);
// Cheap poll: changes whenever snapshot() would answer differently, apart from the position. 0 until
// anything happened.
uint32_t revision();

// Transport. Previous/Next for music and radio (the next station), SkipBack/SkipForward for podcasts.
enum class Command : uint8_t { TogglePlay, Previous, Next, SkipBack, SkipForward };
constexpr uint32_t kSkipBackMs = 15000;
constexpr uint32_t kSkipForwardMs = 30000;
// False when there is no session or the source does not take the command.
bool control(Command command);

// --- Development builds only (BOBO_DEV_TOOLS) ----------------------------------------------------
// CMD:NP:<arg>: inject or clear a stand-in session (no audio). Returns false on a malformed argument
// (always false in release builds). See NowPlaying.cpp.
bool devCommand(const char* arg);

}  // namespace nowplaying
