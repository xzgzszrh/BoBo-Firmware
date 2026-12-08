#pragma once

#include <string>
#include <vector>

#include "ReaderEngines.h"

// The device side of reading engines (ReaderEngines.h): the user's per-format
// choice in sdpaths::kReaderEnginesFile, the installed engines (from the app
// registry) and the decision which app opens a book. UI (main) task only.
namespace apps::engines {

// Installed engines and current grants, sampled once on the UI task.
std::vector<Candidate> installed();
FormatMask installedExtraFormats();
// Cheap revision for live shelves; never touch the UI registry from a worker.
uint32_t catalogRevision();
void invalidateCatalog();
// Public card files only: folders and system/private books never go to apps.
bool publicBookPath(const std::string& path);
bool engineBookFile(const std::string& path);
bool hasEngineForFile(const std::string& path);
inline constexpr const char* kOpenWith = "?";  // One-time chooser, never a saved app id.
// The user's choice for a format ("" = format default, not necessarily 系统).
std::string choiceFor(const std::string& format);
bool setChoice(const std::string& format, const std::string& appId);
// Uninstall removes any saved preference for this app.
void forgetApp(const std::string& appId);

}  // namespace apps::engines
