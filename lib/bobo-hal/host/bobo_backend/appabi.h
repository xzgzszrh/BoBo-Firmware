// bobo-hal host backend for <bobo/appabi.h> (unit tests on the PC). There is no ELF loader on the host: check()
// runs the generic ELF32 checks against a configurable "device" machine (default EM_RISCV + ilp32f, the 4.7"),
// relocate() succeeds only when a test registered an entry function for the next load
// (bobo::appabi::host::setNextEntry), so the activity / one-call flows can be driven without a chip.
#pragma once

#include <cstdio>
#include <cstring>
#include <new>

namespace bobo::appabi {

struct Module {
  Entry entry = nullptr;
  bool relocated = false;
};

namespace host {
// The machine/flags check() accepts (defaults: 243 = EM_RISCV, flags & 0x6 == 0x2). bobo_hal_host.cpp.
uint16_t& machine();
uint32_t& flagsMask();
uint32_t& flagsValue();
// The entry the next relocate() hands out (nullptr: relocate fails like a missing host symbol).
Entry& nextEntry();
inline void setNextEntry(Entry e) { nextEntry() = e; }
int& liveModules();  // relocated and not yet deinit()ed
}  // namespace host

constexpr Arch hostArch() { return Arch::RiscV; }
constexpr const char* archId() { return "host"; }
constexpr const char* archDir() { return "host"; }
constexpr const char* sdkTarget() { return "host"; }

inline Verdict check(const uint8_t* image, const size_t size, char* why, const size_t whySize) {
  auto u16 = [image](size_t o) { return static_cast<uint16_t>(image[o] | (image[o + 1] << 8)); };
  auto u32 = [image](size_t o) {
    return static_cast<uint32_t>(image[o] | (image[o + 1] << 8) | (image[o + 2] << 16) | (uint32_t{image[o + 3]} << 24));
  };
  if (size < 52 || memcmp(image, "\x7f" "ELF", 4) != 0) {
    snprintf(why, whySize, "not an ELF file");
    return Verdict::Damaged;
  }
  if (image[4] != 1 || image[5] != 1) {
    snprintf(why, whySize, "ELF class %u data %u, need 32-bit little-endian", image[4], image[5]);
    return Verdict::OtherDevice;
  }
  if (u16(18) != host::machine()) {
    snprintf(why, whySize, "e_machine %u; this device runs machine %u apps", u16(18), host::machine());
    return Verdict::OtherDevice;
  }
  if ((u32(36) & host::flagsMask()) != host::flagsValue()) {
    snprintf(why, whySize, "float ABI flags 0x%x", static_cast<unsigned>(u32(36)));
    return Verdict::OtherDevice;
  }
  if (u16(16) != 3) {
    snprintf(why, whySize, "e_type %u, need a shared object", u16(16));
    return Verdict::Damaged;
  }
  const uint32_t shoff = u32(32);
  const uint16_t shentsize = u16(46), shnum = u16(48), shstrndx = u16(50);
  if (shentsize != 40 || shnum == 0 || shstrndx >= shnum || shoff > size || size_t{shnum} * 40 > size - shoff) {
    snprintf(why, whySize, "section headers outside the file");
    return Verdict::Damaged;
  }
  for (unsigned i = 0; i < shnum; ++i) {
    const size_t s = shoff + 40 * i;
    if (u32(s + 4) != 8 && (u32(s + 16) > size || u32(s + 20) > size - u32(s + 16))) {
      snprintf(why, whySize, "section %u outside the file", i);
      return Verdict::Damaged;
    }
  }
  return Verdict::Ok;
}

inline int init(Module* m) {
  *m = Module{};
  return 0;
}
inline int relocate(Module* m, const uint8_t*) {
  m->entry = host::nextEntry();
  host::nextEntry() = nullptr;
  if (!m->entry) return -1;
  m->relocated = true;
  ++host::liveModules();
  return 0;
}
inline void deinit(Module* m) {
  if (m->relocated) --host::liveModules();
  *m = Module{};
}
inline Entry entry(const Module& m) { return m.entry; }
template <class Add>
inline void regions(const Module&, const uint8_t*, Add&&) {}

inline Module* load(const char* path, char* err, const size_t errLen) {
  FILE* f = fopen(path, "rb");
  if (!f) {
    snprintf(err, errLen, "cannot open %s", path);
    return nullptr;
  }
  uint8_t buf[4096];
  const size_t n = fread(buf, 1, sizeof(buf), f);
  fclose(f);
  char why[120];
  if (check(buf, n, why, sizeof(why)) != Verdict::Ok) {
    snprintf(err, errLen, "%s", why);
    return nullptr;
  }
  auto* m = new (std::nothrow) Module{};
  if (!m || init(m) != 0 || relocate(m, buf) != 0) {
    if (m) deinit(m);
    delete m;
    snprintf(err, errLen, "relocation failed");
    return nullptr;
  }
  return m;
}
inline void* symbol(Module* m, const char* name) {
  return m && name && !strcmp(name, "app_main") ? reinterpret_cast<void*>(m->entry) : nullptr;
}
inline void unload(Module* m) {
  if (!m) return;
  deinit(m);
  delete m;
}

}  // namespace bobo::appabi
