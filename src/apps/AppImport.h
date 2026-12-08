#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// 应用商店 › 导入 (app-sdk/docs/spec.md §11, docs/apps-platform.md "Local
// import"): app packages in sdpaths::kAppImportDir, put there by hand (USB
// drive, card reader) or uploaded on the device web page (/apps), are checked
// for this board and firmware the way the store's upload check
// (bobo-cloud src/lib/app-check) and app-sdk/tools/elfcheck.py check them,
// and installed when the user confirms, like a store install: the app's
// state.json and user/ survive, and the folder is marked as a local import
// (sdpaths::kAppSourceFile). A package is either
//   - a store zip as `bobo pack` makes it (app.json, mcp.json, the ui file,
//     icon-40.bin / icon-56.bin, elf/s3/app.elf / elf/s31/app.elf, files/...),
//     optionally inside one top folder, or
//   - an unpacked folder: the same store layout, or an install folder as
//     build.py writes it (dist/<target>/<id>/: app.json, app.elf, icon.bin,
//     data files).
// scan() and inspect() read the card (and inflate an ELF of up to 512 KB):
// call them off the render path. install() may take seconds: a worker task.
namespace apps::import {

// The store's limits (bobo-cloud src/lib/app-check/host.ts PLATFORM_LIMITS).
inline constexpr uint32_t kMaxPackageBytes = 2 * 1024 * 1024;  // a zip
inline constexpr uint32_t kMaxInstallBytes = 2 * 1024 * 1024;  // what one board installs
inline constexpr uint32_t kMaxElfBytes = 512 * 1024;
inline constexpr size_t kMaxPackages = 24;  // listed from the import folder

struct Package {
  std::string path;  // the zip or folder on the card
  std::string file;  // its name in the import folder
  bool zip = false;
  std::string id;
  std::string name;
  std::string nameEn;
  std::string version;
  int api = 1;                // app.json "api"
  int elfApi = 0;             // highest level among the ELF's imports; 0 without an ELF
  uint32_t packageBytes = 0;  // the zip, or the folder's files
  uint32_t installBytes = 0;  // what this board installs
  uint32_t elfBytes = 0;
  uint16_t fileCount = 0;  // files this board installs
  bool hasElf = false;
  bool hasLua = false;  // "runtime": "lua" with a valid main.lua (轻应用)
  bool hasUi = false;
  bool hasMcp = false;
  bool hasIcon = false;
  // API 8: what it asks for, as the confirmation lists it (permission names in the UI language,
  // free text as written); installing grants them.
  std::vector<std::string> permissions;
  // Why this board cannot install it, in the UI language (at most a few);
  // empty = installable.
  std::vector<std::string> problems;

  bool ok() const { return problems.empty(); }
  // Name in the UI language, else the app id, else the file name.
  const char* label() const;
};

// The packages in the import folder (zips and folders, at most kMaxPackages,
// by name). Partial uploads (*.part) and dot files are skipped.
std::vector<Package> scan();
// Checks one zip (zip = true) or folder.
bool inspect(const std::string& path, bool zip, Package& out);

// Installs a package this board can install: checks it again, copies its
// files into a staging folder (zip entries CRC-checked), then swaps it in
// (apps::installStaged, origin "import"). The caller invalidates the
// registry on the UI task. `progress` gets bytes done / total.
using Progress = std::function<void(uint32_t done, uint32_t total)>;
bool install(const Package& pkg, std::string& error, const Progress& progress = {});

// Deletes a package from the import folder.
bool removePackage(const Package& pkg);

// A name the web upload may create in the import folder: "<safe>.zip", at
// most 64 bytes, letters, digits, . _ - and no leading dot.
bool validPackageName(const char* name);
std::string packagePath(const char* name);

}  // namespace apps::import
