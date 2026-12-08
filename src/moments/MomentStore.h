#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "components/UiDensity.h"

// 瞬间, the photo app of camera units (AppRegistry "moments"). A moment is a
// folder /moments/<id>/ on the SD card: up to four photos `<n>.jpg` (n = 1..4;
// `<n>.bmp` is the 1-bit preview of the photo page, `thumb.bmp` the list's), the
// narration recorded with the AI key (CapsuleRecorder::startInto: a BCAP named
// `<startedAtMs>-<durationMs>-<rand8hex>.bcap` like a capsule) and meta.json.
// <id> is `<startedAt>-<rand4hex>`, startedAt in Unix seconds (0 when the clock
// was unknown).
//
// Nothing leaves the device until 发给 AI，记成手账 (send()): copies of the
// narration and the photos join the capsule upload queue (ai/CapsuleQueue.h) as
// `<base>.jcap`, `<base>.jpg`, `<base>-2.jpg` ... with base =
// `<startedAtMs>-<narrationMs>-<rand8hex>`, so they go up under one X-Capture-Id,
// the narration with X-Capture-Intent: journal (bobo-cloud docs/API.md 瞬间), and
// retry like any capsule. The moment is in the journal once none of those copies
// is left in the queue or in its failed/ folder. Main loop only.
namespace moments {

constexpr const char* kRoot = "/moments";
constexpr int kMaxPhotos = 4;  // the cloud's limit per capture
// The list's thumbnail.
constexpr int kThumbWidth = ui::px(104);
constexpr int kThumbHeight = ui::px(78);

enum class State : uint8_t {
  Local,      // not sent
  Sending,    // copies wait in the upload queue
  Journaled,  // the cloud took them all: 已记入手账
  Failed,     // the cloud refused one (it is in the queue's failed/ folder)
};

struct Moment {
  std::string id;
  uint32_t startedAt = 0;  // Unix seconds, 0 = unknown
  int photos = 0;          // 1.jpg .. <photos>.jpg
  std::string narration;   // its file name in the folder, "" without one
  uint32_t narrationMs = 0;
  std::string sent;        // the queue's base name of the last send
  int sentPhotos = 0;
  bool done = false;       // Journaled, stored
  State state = State::Local;

  // Narration, photos and sending are open to change.
  bool editable() const { return state == State::Local || state == State::Failed; }
};

// Ids, newest first.
std::vector<std::string> list();
// Reads a moment and works out its state; a sent one whose copies have all
// left the queue is stored as Journaled here. False without a photo.
bool load(const std::string& id, Moment& out);
// The id for a moment about to be shot; nothing is written yet.
std::string newId();
std::string dir(const std::string& id);
std::string photoPath(const std::string& id, int n);
std::string previewPath(const std::string& id, int n);
std::string thumbPath(const std::string& id);
// Its first photo is in dir(id) (CapsulePhotoActivity::Folder): writes
// meta.json and the list thumbnail.
bool created(const std::string& id);
// The recorder saved `savedName` (CapsuleRecorder::savedName()) in dir(id): it
// becomes the narration and the one before it is deleted.
bool setNarration(const std::string& id, const char* savedName);
// 发给 AI，记成手账: copies into the upload queue (see above). Needs a narration:
// the cloud keeps no moment without one.
bool send(const std::string& id);
bool remove(const std::string& id);
// A 1-bit BMP of the JPEG `jpg`, as large as fits maxWidth x maxHeight.
bool makeBmp(const std::string& jpg, const std::string& bmp, int maxWidth, int maxHeight);
// MOMENTS:FAKE | PHOTO:<id> | VOICE:<id>:<seconds> | SEND:<id> | LIST (the text after "MOMENTS:").
void serialCommand(const char* arg);

}  // namespace moments
