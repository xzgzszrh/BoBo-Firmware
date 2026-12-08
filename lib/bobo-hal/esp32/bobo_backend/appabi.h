// bobo-hal ESP32 backend for <bobo/appabi.h>: lib/elf_loader (esp-iot-solution elf_loader 1.3.5) behind
// always-inline forwarders. Module is esp_elf_t itself; init/relocate/deinit are esp_elf_init/relocate/deinit;
// check() and regions() are, token for token, the checkElf()/machineName()/describeLoad() ElfAppActivity.cpp had
// (always inlined there before too: none of them was a function of its own in ElfAppActivity.cpp.o). Included at
// the end of <bobo/appabi.h>.
//
// The loader's headers are included through macro names on purpose. PlatformIO's library finder (LDF, chain mode)
// reads #include lines as text: a plain #include <esp_elf.h> here would make lib/elf_loader a dependency of
// bobo-hal and link it right after bobo-hal's other dependencies (4.7": position 47 -> ~27, moving the ~214 KB of
// libraries in between by its size - the library finder's link-order trap). The project still finds lib/elf_loader through the
// anchor #include lines kept in src/activities/apps/ElfAppActivity.cpp (inside #if 0), exactly where it found it
// before bobo::appabi, so the link order does not change.
#pragma once

#define BOBO_APPABI_ELF_LOADER_CONFIG_H <elf_loader_config.h>
#define BOBO_APPABI_ESP_ELF_H <esp_elf.h>
// The loader's configuration first: it decides esp_elf_t's layout (section or segment loading).
#include BOBO_APPABI_ELF_LOADER_CONFIG_H
#include BOBO_APPABI_ESP_ELF_H
#include <bobo/mem.h>
#include <bobo/storage.h>
#include <sdkconfig.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

namespace bobo::appabi {

using Module = esp_elf_t;

BOBO_INLINE constexpr Arch hostArch() {
#if CONFIG_IDF_TARGET_ESP32S3
  return Arch::Xtensa;
#else
  return Arch::RiscV;
#endif
}
// The ids of src/apps/AppArch.h (store `arch`, package elf/<dir>/app.elf) and app-sdk/build.py --target.
BOBO_INLINE constexpr const char* archId() {
#if CONFIG_IDF_TARGET_ESP32S3
  return "xtensa-esp32s3";
#else
  return "riscv-esp32s31";
#endif
}
BOBO_INLINE constexpr const char* archDir() {
#if CONFIG_IDF_TARGET_ESP32S3
  return "s3";
#else
  return "s31";
#endif
}
BOBO_INLINE constexpr const char* sdkTarget() { return archDir(); }

namespace esp32_detail {
#if CONFIG_IDF_TARGET_ESP32S3
constexpr uint16_t kElfMachine = 94;  // EM_XTENSA
constexpr const char* kElfTarget = "s3";
#else
constexpr uint16_t kElfMachine = 243;  // EM_RISCV
constexpr const char* kElfTarget = "s31";
#endif

// machineName() and checkElf() keep the form they had in ElfAppActivity.cpp - plain functions with internal linkage
// (anonymous namespace), which GCC inlines into their one caller exactly as before; an always_inline check() body
// is inlined earlier in the pipeline and lays ElfAppActivity::load() out differently (S3: -4 B, other branch order).
namespace {
[[maybe_unused]] const char* machineName(const uint16_t machine) {
  switch (machine) {
    case 94:
      return "Xtensa, an ESP32-S3 (--target s3) build";
    case 243:
      return "RISC-V, an ESP32-S31 (--target s31) build";
    default:
      return "not an ESP32 app";
  }
}

// Checked before the loader trusts any offset in the image: an app built for
// the other board's CPU would relocate into garbage, a cut-off file would make
// the loader read past it.
[[maybe_unused]] Verdict checkElf(const uint8_t* image, const size_t size, char* why, const size_t whySize) {
  const auto* h = reinterpret_cast<const elf32_hdr_t*>(image);
  if (size < sizeof(elf32_hdr_t) || memcmp(h->ident, "\x7f" "ELF", 4) != 0) {
    snprintf(why, whySize, "not an ELF file");
    return Verdict::Damaged;
  }
  if (h->ident[4] != 1 || h->ident[5] != 1) {  // ELFCLASS32, ELFDATA2LSB
    snprintf(why, whySize, "ELF class %u data %u, need 32-bit little-endian", h->ident[4], h->ident[5]);
    return Verdict::OtherDevice;
  }
  if (h->machine != kElfMachine) {
    snprintf(why, whySize, "e_machine %u (%s); this device runs --target %s apps", h->machine, machineName(h->machine),
             kElfTarget);
    return Verdict::OtherDevice;
  }
#if CONFIG_IDF_TARGET_ESP32S31
  // The firmware passes floats in FP registers (ilp32f); a soft-float app would not.
  if ((h->flags & 0x6) != 0x2) {
    snprintf(why, whySize, "float ABI flags 0x%x, need ilp32f (app-sdk/build.py --target s31)",
             static_cast<unsigned>(h->flags));
    return Verdict::OtherDevice;
  }
#endif
  if (h->type != 3) {  // ET_DYN
    snprintf(why, whySize, "e_type %u, need a shared object", h->type);
    return Verdict::Damaged;
  }
  if (h->shentsize != sizeof(elf32_shdr_t) || h->shnum == 0 || h->shstrndx >= h->shnum || h->shoff > size ||
      static_cast<size_t>(h->shnum) * sizeof(elf32_shdr_t) > size - h->shoff) {
    snprintf(why, whySize, "section headers outside the file");
    return Verdict::Damaged;
  }
  if (h->phnum && (h->phentsize != sizeof(elf32_phdr_t) || h->phoff > size ||
                   static_cast<size_t>(h->phnum) * sizeof(elf32_phdr_t) > size - h->phoff)) {
    snprintf(why, whySize, "program headers outside the file");
    return Verdict::Damaged;
  }
  const auto* sh = reinterpret_cast<const elf32_shdr_t*>(image + h->shoff);
  for (unsigned i = 0; i < h->shnum; ++i) {
    if (sh[i].type != 8 /* SHT_NOBITS */ && (sh[i].offset > size || sh[i].size > size - sh[i].offset)) {
      snprintf(why, whySize, "section %u outside the file", i);
      return Verdict::Damaged;
    }
  }
  return Verdict::Ok;
}
}  // namespace
}  // namespace esp32_detail

BOBO_INLINE Verdict check(const uint8_t* image, const size_t size, char* why, const size_t whySize) {
  return esp32_detail::checkElf(image, size, why, whySize);
}

BOBO_INLINE int init(Module* m) { return esp_elf_init(m); }
BOBO_INLINE int relocate(Module* m, const uint8_t* image) { return esp_elf_relocate(m, image); }
BOBO_INLINE void deinit(Module* m) { esp_elf_deinit(m); }
BOBO_INLINE Entry entry(const Module& m) { return m.entry; }

// Where the loader put the app, for crash reports: the code's run address and
// each data block, with their addresses in app.elf.
template <class Add>
BOBO_INLINE void regions(const Module& elf, const uint8_t* image, Add&& add) {
  const auto* h = reinterpret_cast<const elf32_hdr_t*>(image);
#if CONFIG_ELF_LOADER_BUS_ADDRESS_MIRROR
  // Sections are copied one by one; .text runs from the instruction-bus alias
  // of its copy, which the entry point already points into.
  const esp_elf_sec_t& text = elf.sec[ELF_SEC_TEXT];
  const uint32_t textRun = reinterpret_cast<uintptr_t>(elf.entry) - h->entry + text.v_addr;
  add(text.v_addr, textRun, text.size);
  for (const int s : {ELF_SEC_DATA, ELF_SEC_RODATA, ELF_SEC_DRLRO, ELF_SEC_BSS})
    add(elf.sec[s].v_addr, elf.sec[s].addr, elf.sec[s].size);
#else
  // One block holds every PT_LOAD segment at its offset from the first.
  const auto* ph = reinterpret_cast<const elf32_phdr_t*>(image + h->phoff);
  uint32_t end = elf.svaddr;
  for (unsigned i = 0; i < h->phnum; ++i)
    if (ph[i].type == PT_LOAD) end = std::max<uint32_t>(end, ph[i].vaddr + ph[i].memsz);
  add(elf.svaddr, reinterpret_cast<uintptr_t>(elf.psegment), end - elf.svaddr);
#endif
}

// --- one-call form (not used by the firmware today: generates no code until something calls it) -------------
inline Module* load(const char* path, char* err, const size_t errLen) {
  if (err && errLen) err[0] = '\0';
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("APPS", path, file)) {
    if (err) snprintf(err, errLen, "cannot open %s", path);
    return nullptr;
  }
  const size_t size = file.fileSize();
  auto* image = size >= 64 ? static_cast<uint8_t*>(bobo::mem::alloc(size, bobo::mem::Psram | bobo::mem::Byte)) : nullptr;
  size_t got = 0;
  while (image && got < size) {
    const int n = file.read(image + got, size - got);
    if (n <= 0) break;
    got += static_cast<size_t>(n);
  }
  file.close();
  char why[120] = "short read or no memory";
  Module* m = nullptr;
  if (image && got == size && check(image, size, why, sizeof(why)) == Verdict::Ok) {
    m = new (std::nothrow) Module{};
    if (m && (init(m) != 0 || relocate(m, image) != 0)) {
      deinit(m);
      delete m;
      m = nullptr;
      snprintf(why, sizeof(why), "relocation failed (a missing host symbol is logged)");
    }
  }
  if (image) bobo::mem::free(image);
  if (!m && err) snprintf(err, errLen, "%s", why);
  return m;
}
// esp_elf keeps no symbol table after relocation: the entry is the one symbol it knows.
inline void* symbol(Module* m, const char* name) {
  return m && name && !strcmp(name, "app_main") ? reinterpret_cast<void*>(m->entry) : nullptr;
}
inline void unload(Module* m) {
  if (!m) return;
  deinit(m);
  delete m;
}

}  // namespace bobo::appabi
