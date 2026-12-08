#pragma once

#include <SdPaths.h>

#include <cstdint>

// 闪念胶囊 upload queue. The capture directory is the queue: CapsuleRecorder
// writes `<startedAtMs>-<durationMs>-<rand8hex>.bcap` there (`.part` while it
// records), each file a complete capture-audio request body. One upload runs
// at a time on the planner worker; a 200 deletes the file, a capture the cloud
// rejects moves to failed/, anything else retries later.
// Photos for capsules (CapsulePhotoActivity, camera units) wait in the same
// directory as `<owner>.jpg` / `<owner>-<n>.jpg`: a recording's photo goes up
// after the recording, with its upload id; one owned by a capsule id (from
// 胶囊仓) goes up as that capsule's (bobocloud::plannerPhotoUpload). 409 (the
// capsule has 4) moves one to failed/ as well.
// 瞬间 (moments/MomentStore.h) sends `<base>.jcap`: a recording like a .bcap that
// goes up with X-Capture-Intent: journal, with its photos `<base>.jpg` ...
// A recording that adds to a capsule (`<base>@<ref>.bcap`, CapsuleRecorder.h) goes
// up with X-Capture-Ref: <ref>; its upload id is that of `<base>.bcap`.
namespace voice::capsule {

constexpr const char* kDir = sdpaths::kCapsulesDir;
// Captures the cloud will never take (400/409/413/415, unreadable) end up here.
constexpr const char* kFailedDir = sdpaths::kCapsulesFailedDir;
// The recorder refuses new captures while this many wait for upload.
constexpr int kMaxPending = 50;

// Main loop, every pass; cheap until there is work.
void tick();
// A capture landed, Wi-Fi came up, or the 事项 / 胶囊仓 page opened: rescan,
// clear a 401/403 pause and allow an attempt while Wi-Fi is down (the planner
// worker brings it up). Any task.
void kick();
// Stops the running upload at its next body chunk; the file stays and goes out
// later. Idempotent; any task.
void cancelUpload();
// An upload is admitted and its result not yet handled.
bool uploading();
// Captures waiting for upload, as of the last directory scan.
int pendingCount();
// Photos waiting for upload, as of the last directory scan.
int pendingPhotos();
// Recordings waiting for upload that add to capsule `ref` (`<base>@<ref>.bcap`): reads the directory,
// main task only (SecretaryThreadActivity shows 语音追加待上传). scans() moves whenever the queue was
// rescanned, so a page asks again only then.
int pendingAppends(const char* ref);
uint32_t scans();
// A recording that added to capsule `ref` went up (main loop). Weak no-op here; agent/Secretary.cpp
// follows that item's conversation up (the cloud transcribes, then BoBo answers).
void appendUploaded(const char* ref);

// True while a capture is being recorded or written (CapsuleRecorder).
bool busy();

}  // namespace voice::capsule
