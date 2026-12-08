// bobo-hal: native (ELF) apps - the loader behind ElfAppActivity.
//
// A native app is a position-independent shared object built per CPU (app-sdk/build.py --target s3 | s31 | sf57),
// entry app_main(argc, argv), importing only BoBo's host API (app-sdk/host_symbols.json = the kSymbols table of
// src/apps/ElfHostApi.cpp). Light apps (Lua, API 7) and ui.json apps do not use this interface.
//
//   Arch / hostArch()   the CPU family of this firmware; archId() is the store's `arch` id and archDir() the
//                       package folder (elf/<archDir>/app.elf) - the ids of src/apps/AppArch.h and the cloud's
//                       app-check ARCHS; sdkTarget() the app-sdk/build.py --target that builds for it.
//   Module              a loaded app (backend type: ESP32 = esp_elf_t of lib/elf_loader; SiFli = an RT-Thread
//                       dlmodule plus BoBo's record of it; host = a test double).
//
// One-call form:
//   load(path, err, errLen) -> Module*   read app.elf, check() it, relocate it into executable PSRAM, resolve its
//                                        imports against the host API, maintain the I/D caches; nullptr and a
//                                        reason in err on any failure (nothing stays allocated)
//   symbol(m, name)                      an exported function/object of the app (always "app_main")
//   unload(m)                            stop owning it: code, data, the Module itself
// Step form (ElfAppActivity: it reads the image itself and hashes/records it between the steps):
//   check(image, size, why, whySize)     everything verifiable before any byte of the image is trusted: ELF
//                                        class/endianness, this CPU (e_machine) and float ABI, ET_DYN, section and
//                                        program headers inside the file - and, where the loader itself does not
//                                        refuse them (SiFli dlmodule), relocation types and imports. Verdict::
//                                        OtherDevice = an app for another chip ("此应用不支持本设备").
//   init(m) / relocate(m, image) -> 0    prepare a zeroed Module, then load a checked image into it (0 = ok); the
//                                        image buffer may be freed afterwards
//   deinit(m)                            release what relocate() allocated (the Module object stays the caller's)
//   entry(m)                             app_main
//   regions(m, image, add)               where the app's blocks went, for crash reports: add(linkAddr, runAddr,
//                                        size) per block, while `image` is still the file image
// The ESP32 backend is lib/elf_loader's esp_elf_* behind always-inline forwarders (the step form compiles to the
// calls ElfAppActivity made before); the one-call form is header-inline and generates nothing until it is used.
#pragma once

#include <bobo/hal.h>

#include <cstddef>
#include <cstdint>

namespace bobo::appabi {

enum class Arch : uint8_t { Xtensa, RiscV, ArmV8mMain };
enum class Verdict : uint8_t { Ok, OtherDevice, Damaged };
using Entry = int (*)(int argc, char** argv);

}  // namespace bobo::appabi

// Defines: Module; constexpr hostArch(), archId(), archDir(), sdkTarget(); load/symbol/unload; check/init/relocate/
// deinit/entry; template regions().
#include <bobo_backend/appabi.h>
