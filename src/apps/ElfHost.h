#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "../../app-sdk/include/bobo_app.h"

class GfxRenderer;

// API 4 host services for ELF apps (app-sdk/include/bobo_app.h): read-only TF
// card access, audio output and image decoding. ElfHostApi.cpp exports them;
// ElfAppActivity releases whatever an app left open when it stops.
namespace apps::elfhost {

// --- TF card (ElfHostSd.cpp) --------------------------------------------------
// Validates an app-supplied absolute card path: "/..." UTF-8, <= 255 bytes, no
// "." / ".." parts, no backslashes or control bytes, nothing under /.bobo.
bool cardPath(const char* path, std::string& out);
int sdOpen(const char* path);
int sdRead(int handle, void* buf, size_t size);
bool sdSeek(int handle, uint32_t offset);
int32_t sdSize(int handle);
void sdClose(int handle);
int sdDirOpen(const char* path);
bool sdDirNext(int handle, bobo_sd_entry_t* entry);
void sdDirClose(int handle);
void sdCloseAll();

// --- Audio (ElfHostAudio.cpp) -------------------------------------------------
// Delivers BOBO_AUDIO_EV_* to the app; called on the audio task.
using AudioEventSink = void (*)(int code);
int audioOpen(uint32_t sampleRate, int channels, AudioEventSink sink);
size_t audioWrite(const int16_t* pcm, size_t frames);
size_t audioSpace();
uint32_t audioPlayed();
uint32_t audioBufferedMs();
int audioPause(bool paused);
void audioFlush();
void audioSetVolume(int percent);
int audioState();
int audioRoute(char* name, size_t size);
// Stops the sound, ends the speaker session (unless another user took it
// over) and frees the buffers. Safe to call when closed.
void audioClose();
// PSRAM the speaker session needs at once (VoiceAudio's queues + ours).
size_t audioPsramNeed();

// --- Images (ElfHostImage.cpp) ------------------------------------------------
// `path` is a resolved card or app-folder path; scratch is a file the host may
// overwrite (in the app's folder). Drawing goes to `r`, clipped to the box.
bool imageDraw(GfxRenderer& r, const std::string& path, int x, int y, int w, int h, int flags,
               const std::string& scratch);
bool imageDrawMem(GfxRenderer& r, const void* data, size_t size, int x, int y, int w, int h, int flags,
                  const std::string& scratch);
bool imageSave(const std::string& path, uint32_t offset, uint32_t length, const std::string& dst, int w, int h,
               int flags, const std::string& scratch);
// BOBO_IMAGE_GRAY bookkeeping: bobo_clear starts a whole new frame; at
// bobo_refresh the host runs the grayscale pass when a gray image is new on
// the panel (or the refresh is HALF/FULL). imageRefresh() returns true when it
// displayed the frame itself, else the caller refreshes with `mode`, which it
// may have raised to HALF (gray left the panel: a FAST would leave gray dots).
void imageFrameCleared();
bool imageRefresh(GfxRenderer& r, int& mode);
// The panel shows something else (another screen, the app exited).
void imageForgetPanel();
bool imageSaveMem(const void* data, size_t size, const std::string& dst, int w, int h, int flags,
                  const std::string& scratch);

// --- Export table (ElfHostApi.cpp) -------------------------------------------
// The API level that added an exported symbol (app-sdk/host_symbols.json
// "since"); 0 when the firmware does not export it. 导入 checks an app.elf's
// imports with it before installing (apps/AppImport.cpp).
int exportedSymbolApi(const char* name);

// --- Network (ElfHostApi.cpp) ------------------------------------------------
// An app keeps Wi-Fi up from its first network call until it stops; this lets it go.
void netClose();

}  // namespace apps::elfhost
