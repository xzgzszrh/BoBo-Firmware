#pragma once

#include <bobo/storage.h>
#include <Logging.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace ProgressFile {

// Writes `len` bytes of reader progress to `<cachePath>/progress.bin` without
// ever leaving the canonical file half-written.
//
// The bytes go to a temporary `progress.bin.tmp` first; only once that is fully
// written and closed is it renamed over progress.bin. An interrupted write
// (power loss or a crash mid-SPI) therefore damages only the throwaway temp file.
// Previously a truncate-in-place write that was cut short left progress.bin with
// a broken FAT cluster chain that the firmware could neither rewrite nor clear,
// stranding the book on an old page (issue #2275).
//
// This is crash-safe, not metadata-atomic: on FAT the replace is remove + rename,
// two separate directory operations. A crash between them leaves only the temp
// file, which is complete by then (it is closed before the old file is removed);
// recover() moves it into place, so readers call it before reading progress.bin.
//
// Note: this prevents corruption on a healthy card going forward. It cannot
// repair an already-corrupted progress.bin -- removing the stale file may itself
// fail at the FAT level, in which case recovery still requires fsck on a host.
//
// Returns true only if the new progress.bin is fully in place.
inline bool writeAtomic(const std::string& cachePath, const uint8_t* data, size_t len) {
  const std::string finalPath = cachePath + "/progress.bin";
  const std::string tmpPath = cachePath + "/progress.bin.tmp";

  {
    bobo::storage::File f;
    if (!bobo::storage::openFileForWrite("PRG", tmpPath, f)) {
      LOG_ERR("PRG", "Could not open temp progress file for write: %s", tmpPath.c_str());
      return false;
    }
    const size_t written = f.write(data, len);
    if (written != len) {
      LOG_ERR("PRG", "Short write saving progress to %s: %u/%u bytes", tmpPath.c_str(), (unsigned)written,
              (unsigned)len);
      return false;
    }
    f.flush();
    // f (the temp file) is closed at scope exit (DESTRUCTOR_CLOSES_FILE=1) before
    // the rename below -- SdFat must not rename a path that still has an open FsFile.
  }

  // SdFat's rename does not overwrite an existing destination, so drop the old
  // canonical file first. The brief window where neither file exists reads as
  // "no saved progress" on next launch -- never a corrupt, unclearable file.
  bobo::storage::remove(finalPath.c_str());
  if (!bobo::storage::rename(tmpPath.c_str(), finalPath.c_str())) {
    LOG_ERR("PRG", "Failed to rename temp progress into place: %s", finalPath.c_str());
    return false;
  }
  return true;
}

// Call before reading `<cachePath>/progress.bin`. Only the temp file left: a
// crash hit writeAtomic() between remove and rename, and the temp is complete,
// so it becomes progress.bin. Both present: the temp may be a cut-short write,
// so the canonical file wins and the temp is dropped.
inline void recover(const std::string& cachePath) {
  const std::string finalPath = cachePath + "/progress.bin";
  const std::string tmpPath = cachePath + "/progress.bin.tmp";
  if (!bobo::storage::exists(tmpPath.c_str())) return;
  if (bobo::storage::exists(finalPath.c_str())) {
    bobo::storage::remove(tmpPath.c_str());
    return;
  }
  if (bobo::storage::rename(tmpPath.c_str(), finalPath.c_str())) {
    LOG_INF("PRG", "Recovered saved progress from %s", tmpPath.c_str());
  } else {
    LOG_ERR("PRG", "Could not move %s into place", tmpPath.c_str());
  }
}

}  // namespace ProgressFile
