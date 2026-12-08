#pragma once

#include <cstdint>
#include <string>

namespace weread {
// Validate the staged normal package BEFORE replacing an install. Also rejects Lite and
// a pending uninstall; that cleanup must finish (uninstall() or next boot) before reinstall.
bool validPackageAt(const std::string& dir);
inline constexpr char kPackageId[] = "weread-skill";  // package id; the firmware launch target is "weread"

// A lock-free snapshot; false before the boot scan. Never probes the card.
bool installed();
// After mounting the card and the normal data-dir migration, before starting WeRead services.
void migrateInstall();
// Call after successfully publishing a weread-skill package (also on update/side-load).
void refreshInstalled();
// UI task, outside the reader. True only when all local cleanup is durable. Retry false.
bool uninstall();
// An uninstall that could not finish yet (its marker is on the card): installs wait for it.
bool removalPending();
// The package the firmware carries (WeReadPackage.generated.h): its app.json, nullptr on
// Lite; its size in bytes; and both files written into `dir` (the store's staging folder).
// The store lists it when the cloud has no installable entry, so an uninstall can always be
// undone (apps::install, StoreApp::bundled).
const char* bundledAppJson();
uint32_t bundledSize();
bool stageBundled(const std::string& dir);
}  // namespace weread
