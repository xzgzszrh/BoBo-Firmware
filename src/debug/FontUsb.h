#pragma once

#include <ArduinoJson.h>

#include <cstdint>

class GfxRenderer;
class MappedInputManager;

// Font transfer over the USB cable (`font.*`, app-sdk/docs/font-protocol.md): the BoBo website lists,
// installs, updates and removes the font families on the card through the dev protocol's framing
// (DevProtocol.cpp dispatches). No command needs Developer Mode: they only touch font families, and
// every file is checked (name, magic, size, SHA-256) before it replaces anything.
//
// font.begin opens a session for one family: the files are staged (FontInstaller), checked as they
// stream in (font.data carries raw bytes after its request line) and swapped in by font.commit
// (FontDownloadJob::commit). Meanwhile UsbFontImportActivity shows the progress; Back there ends the
// session.
namespace fontusb {

inline constexpr int kVersion = 1;  // sys.info "font_protocol"

// One font.* command: fills `out` (the reply's data) and returns true, or fills `error` (code, msg and
// the extra fields some codes carry) and returns false. Main loop, as every dev-protocol handler.
using Handler = bool (*)(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out,
                         JsonObject error);
bool cmdInfo(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out, JsonObject error);
bool cmdBegin(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out, JsonObject error);
bool cmdOpen(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out, JsonObject error);
// Reads the `len` raw bytes that follow the request line from USB before it answers.
bool cmdData(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out, JsonObject error);
bool cmdClose(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out, JsonObject error);
bool cmdCommit(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out,
               JsonObject error);
bool cmdAbort(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out, JsonObject error);
bool cmdRemove(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out,
               JsonObject error);

// Main loop (devproto::loop): ends a session nobody continued for 60 s, or one cancelled on the device.
void loop();

// A session is open: background font downloads wait (main.cpp).
bool sessionOpen();

// What the progress screen shows.
struct Progress {
  uint32_t session = 0;  // 0: none open
  char family[64] = {};  // the display name, else the folder name
  char file[64] = {};    // the file being received ("" before the first one)
  uint32_t fileDone = 0;
  uint32_t fileSize = 0;
  uint32_t done = 0;   // bytes of the session so far (checked files and the current one)
  uint32_t total = 0;  // what font.begin announced (0: unknown)
};
Progress progress();

// Back on the progress screen, or the screen closed under it: session `session` ends (now or at the
// next loop pass); the host's next request for it gets `cancelled`.
void cancel(uint32_t session);

}  // namespace fontusb
