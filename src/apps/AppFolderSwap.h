#pragma once

#include <string>

namespace apps {
inline std::string swapReadyPath(const std::string& root, const std::string& id) { return root + "/.ready-" + id; }
inline std::string swapBackupPath(const std::string& root, const std::string& id, int mask) {
  return root + "/.old" + char('0' + mask) + "-" + id;
}
constexpr int kSwapBackupCount = 4;  // state.json and user/, one bit per path

// The only commit point is ready -> live. Keep user data out of disposable download folders.
// The old folder's name records which mutable paths existed, so rollback (even after a reset)
// never treats packaged defaults as local data. No copies of the user's files or journal writes.
template <class Files>
bool swapAppFolder(Files& fs, const std::string& root, const std::string& id, const std::string& staging,
                   std::string& why) {
  const std::string live = root + "/" + id;
  const std::string ready = swapReadyPath(root, id);
  const char* const data[] = {"/state.json", "/user"};
  auto backup = [&](int mask) { return swapBackupPath(root, id, mask); };
  auto fail = [&](const char* message) {
    why = message;
    return false;
  };
  auto restore = [&](const std::string& old, int mask) {
    for (int i = 0; i < 2; ++i) {
      if ((mask & (1 << i)) && !fs.exists(old + data[i]) && !fs.move(ready + data[i], old + data[i])) return false;
    }
    return fs.move(old, live);
  };
  // Repair any interrupted swap before ever reusing its private folders.
  for (int mask = 0; mask < kSwapBackupCount; ++mask) {
    const std::string old = backup(mask);
    if (!fs.exists(old)) continue;
    if (!fs.exists(live)) {
      if (!restore(old, mask)) return fail("could not restore previous install");
    } else if (fs.exists(old + data[0]) || fs.exists(old + data[1]) || !fs.drop(old)) {
      return fail("could not clear previous install");
    }
  }
  if (fs.exists(ready) && !fs.drop(ready)) return fail("could not clear previous staging");
  if (!fs.exists(live)) return fs.move(staging, live) || fail("could not publish new install");

  const int mask = (fs.exists(live + data[0]) ? 1 : 0) | (fs.exists(live + data[1]) ? 2 : 0);
  const std::string old = backup(mask);
  if (!fs.move(staging, ready)) return fail("could not prepare update");
  if (!fs.move(live, old)) {
    fs.move(ready, staging);
    return fail("could not back up installed copy");
  }
  bool ok = true;
  for (int i = 0; i < 2; ++i) {
    if (!(mask & (1 << i))) continue;
    const auto dest = ready + data[i];
    // A sideload may ship defaults. Keep them only where no local data exists.
    if ((fs.exists(dest) && !fs.drop(dest)) || !fs.move(old + data[i], dest)) {
      ok = false;
      break;
    }
  }
  if (!ok || !fs.move(ready, live)) {
    if (!restore(old, mask)) return fail("could not restore previous install; kept recovery folders");
    fs.move(ready, staging);  // only package files remain here
    return fail("could not publish update; previous install restored");
  }
  if (!fs.exists(old + data[0]) && !fs.exists(old + data[1])) fs.drop(old);  // safe to retry cleanup next time
  return true;
}
}  // namespace apps
