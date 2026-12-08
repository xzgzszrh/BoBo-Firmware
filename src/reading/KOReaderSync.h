#pragma once

#include <KOReaderSyncClient.h>

#include <cstdint>
#include <optional>
#include <string>

#include "ProgressSync.h"

// KOReader progress sync (kosync) for the local books on the SD card: the
// open book's state, a small record per book (<book cache>/kosync.bin) and
// one background worker that runs every request in turn.
//
// The worker's stack is in PSRAM (voice::PsramTask), allocated once; it never
// starts or stops Wi-Fi (that writes NVS, which a PSRAM stack must not do).
// Screens that need the network bring Wi-Fi up first; automatic syncs only
// run while it is already connected. TLS and the book's XHTML streaming never
// overlap: a push maps its XPointer before connecting, a pull after closing.
namespace kosync {

// --- Configuration (main task) ---------------------------------------------
bool hasCredentials();
// Credentials set and 自动同步 on: the reader syncs local books by itself.
bool autoSyncEnabled();
// A book kosync can sync: EPUB / TXT / MD on the card, outside the 微信读书 store.
bool localBook(const std::string& path);
// The settings page changed the account or server: forget a rejected login.
void settingsChanged();

// --- Outcome of a request ---------------------------------------------------
enum class Result : uint8_t {
  Ok,
  NotFound,       // the server has no record for the book
  NoCredentials,  // no account set
  NoWifi,
  Network,
  AuthFailed,
  Server,
  LowMemory,
  UserExists,
  NoDocument,    // the book could not be read (document id)
  CloudChanged,  // an automatic upload found a newer cloud position and held back
};
const char* resultName(Result result);

enum class Kind : uint8_t { None, Pull, Push, Compare, Auth, Register };

// The last finished request, for 上次同步 and KOSYNC:STATUS.
struct LastSync {
  Kind kind = Kind::None;
  Result result = Result::Ok;
  int16_t http = 0;
  uint32_t at = 0;  // epoch seconds; 0 when the clock was not set
  char book[48] = {};
};
LastSync lastSync();

// A reader position.
struct Position {
  int spine = -1;
  std::optional<uint32_t> offset;  // visible codepoints into the spine item
  float chapterFraction = 0.0f;
  float percent = 0.0f;  // 0..1 of the book
};

// --- The open book (KOReaderProgressSync; any task unless noted) ------------
// Main task. `at` is where the book opened.
void bookOpened(const std::string& path, const std::string& cachePath, const Position& at, bool hasLocalProgress);
// A page is on screen (render task). The first one after bookOpened(), or
// after a jump to the cloud, is the baseline, not a move.
void notePosition(const Position& at);
// Main task: schedules the open check and debounced uploads, flushes the
// record, and returns a cloud position to jump to or offer.
reading::ProgressOffer poll();
// Main task: the reader moved to the offered position, or stayed (a local move).
void resolveOffer(bool jumped);
// Main task: flushes the record; an unsent move goes up in the background
// when Wi-Fi is connected.
void bookClosed();
bool bookOpen(const std::string& path);

// --- Requests from screens and the serial console (main task) ---------------
// One at a time; a new one replaces a queued one. Wi-Fi must be connected.
enum class Request : uint8_t { Compare, Push, Auth, Register };

struct Report {
  bool done = false;
  Request request = Request::Compare;
  Result result = Result::Ok;
  int http = 0;
  std::string document;
  bool hasLocal = false;
  Position local;
  int localChapter = 0;  // 1-based contents position
  bool hasRemote = false;
  KOReaderProgress remote;
  bool remoteMapped = false;  // remoteAt places the record in this book
  Position remoteAt;
  int remoteChapter = 0;
};

// Request id, or 0 when the worker cannot start.
uint32_t start(Request request, const std::string& path = "");
// True once request `id` is done, with its report copied to `out`.
bool report(uint32_t id, Report& out);
bool busy();

// 用云端进度 after a Compare: the open book takes it as a jump (the caller
// moves the reader); a closed book gets it written to its progress.bin.
bool useRemote(const std::string& path, const Report& report);

// KOSYNC:STATUS / KOSYNC:PULL:<path> / KOSYNC:PUSH:<path>.
void serialCommand(const char* arg);

}  // namespace kosync
