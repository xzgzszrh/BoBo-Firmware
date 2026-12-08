#!/usr/bin/env python3
"""bobo-hal appabi codemod: BoBo's ELF app host (src/activities/apps/ElfAppActivity.{h,cpp}) loads apps through
<bobo/appabi.h> instead of calling lib/elf_loader (esp_elf_*) directly.

The mechanical part is this script, not hand edits, so it can be re-run after other
branches merge (drop the output commit, merge, run again).

  python -I scripts/bobo_appabi_codemod.py <checkout> [--dry-run] [--report FILE]

What is rewritten (ElfAppActivity.cpp / ElfAppActivity.h only: the loader's only call sites; `git grep esp_elf src`)
  names    esp_elf_t -> bobo::appabi::Module; esp_elf_init / esp_elf_relocate / esp_elf_deinit ->
           bobo::appabi::init / relocate / deinit; elf_->entry(...) -> bobo::appabi::entry(*elf_)(...);
           ElfVerdict -> bobo::appabi::Verdict; checkElf( -> bobo::appabi::check(
  blocks   the arch-specific pieces move into the backend: kElfMachine/kElfTarget, machineName(), enum ElfVerdict
           and checkElf() are deleted here (lib/bobo-hal/esp32/bobo_backend/appabi.h has them token for token as
           check()); describeLoad()'s esp_elf internals become one bobo::appabi::regions() call with the same lambda
  includes <elf_loader_config.h> + <esp_elf.h> -> <bobo/appabi.h>, and the two loader includes stay as an `#if 0`
           anchor: PlatformIO's LDF reads #include lines as text, so lib/elf_loader is still found through this file
           and keeps its link position (the ESP32 backend includes the loader through macro names, invisible to the
           LDF - see that header); the header's `struct esp_elf;` -> #include <bobo/appabi.h>
On ESP32 every replacement is an always-inline forwarder or the same code moved into an always-inline function
(checkElf/machineName/describeLoad were already inlined into ElfAppActivity::load), so the object code is the same.
Idempotent: a second run changes nothing. Line endings (CRLF in the work tree) are preserved.
"""
import argparse
import os
import re

CPP = 'src/activities/apps/ElfAppActivity.cpp'
HDR = 'src/activities/apps/ElfAppActivity.h'

INCLUDE_OLD = """// The loader's configuration first: it decides esp_elf_t's layout (section or segment loading).
#include <elf_loader_config.h>
#include <esp_elf.h>
"""
INCLUDE_NEW = """#include <bobo/appabi.h>
// LDF anchor, never compiled: PlatformIO's library finder reads #include lines as text (also inside #if 0) and
// finds lib/elf_loader through these two, as before bobo::appabi, so its link position stays the same. The code
// loads apps through <bobo/appabi.h> (ESP32: lib/elf_loader behind always-inline forwarders).
#if 0
#include <elf_loader_config.h>
#include <esp_elf.h>
#endif
"""

ARCH_BLOCK_OLD = """#if CONFIG_IDF_TARGET_ESP32S3
constexpr uint16_t kElfMachine = 94;  // EM_XTENSA
constexpr const char* kElfTarget = "s3";
#else
constexpr uint16_t kElfMachine = 243;  // EM_RISCV
constexpr const char* kElfTarget = "s31";
#endif

const char* machineName(const uint16_t machine) {
  switch (machine) {
    case 94:
      return "Xtensa, an ESP32-S3 (--target s3) build";
    case 243:
      return "RISC-V, an ESP32-S31 (--target s31) build";
    default:
      return "not an ESP32 app";
  }
}

enum class ElfVerdict : uint8_t { Ok, OtherDevice, Damaged };

// Checked before the loader trusts any offset in the image: an app built for
// the other board's CPU would relocate into garbage, a cut-off file would make
// the loader read past it.
ElfVerdict checkElf(const uint8_t* image, const size_t size, char* why, const size_t whySize) {
  const auto* h = reinterpret_cast<const elf32_hdr_t*>(image);
  if (size < sizeof(elf32_hdr_t) || memcmp(h->ident, "\\x7f" "ELF", 4) != 0) {
    snprintf(why, whySize, "not an ELF file");
    return ElfVerdict::Damaged;
  }
  if (h->ident[4] != 1 || h->ident[5] != 1) {  // ELFCLASS32, ELFDATA2LSB
    snprintf(why, whySize, "ELF class %u data %u, need 32-bit little-endian", h->ident[4], h->ident[5]);
    return ElfVerdict::OtherDevice;
  }
  if (h->machine != kElfMachine) {
    snprintf(why, whySize, "e_machine %u (%s); this device runs --target %s apps", h->machine, machineName(h->machine),
             kElfTarget);
    return ElfVerdict::OtherDevice;
  }
#if CONFIG_IDF_TARGET_ESP32S31
  // The firmware passes floats in FP registers (ilp32f); a soft-float app would not.
  if ((h->flags & 0x6) != 0x2) {
    snprintf(why, whySize, "float ABI flags 0x%x, need ilp32f (app-sdk/build.py --target s31)",
             static_cast<unsigned>(h->flags));
    return ElfVerdict::OtherDevice;
  }
#endif
  if (h->type != 3) {  // ET_DYN
    snprintf(why, whySize, "e_type %u, need a shared object", h->type);
    return ElfVerdict::Damaged;
  }
  if (h->shentsize != sizeof(elf32_shdr_t) || h->shnum == 0 || h->shstrndx >= h->shnum || h->shoff > size ||
      static_cast<size_t>(h->shnum) * sizeof(elf32_shdr_t) > size - h->shoff) {
    snprintf(why, whySize, "section headers outside the file");
    return ElfVerdict::Damaged;
  }
  if (h->phnum && (h->phentsize != sizeof(elf32_phdr_t) || h->phoff > size ||
                   static_cast<size_t>(h->phnum) * sizeof(elf32_phdr_t) > size - h->phoff)) {
    snprintf(why, whySize, "program headers outside the file");
    return ElfVerdict::Damaged;
  }
  const auto* sh = reinterpret_cast<const elf32_shdr_t*>(image + h->shoff);
  for (unsigned i = 0; i < h->shnum; ++i) {
    if (sh[i].type != 8 /* SHT_NOBITS */ && (sh[i].offset > size || sh[i].size > size - sh[i].offset)) {
      snprintf(why, whySize, "section %u outside the file", i);
      return ElfVerdict::Damaged;
    }
  }
  return ElfVerdict::Ok;
}

"""
ARCH_BLOCK_NEW = """// The ELF checks (this CPU, float ABI, header bounds) are bobo::appabi::check(): they differ per chip.

"""

DESCRIBE_OLD = """void describeLoad(const esp_elf_t& elf, const uint8_t* image, HalSystem::AppRecord& record) {
  const auto* h = reinterpret_cast<const elf32_hdr_t*>(image);
  const auto add = [&record](const uint32_t link, const uint32_t addr, const uint32_t size) {
    if (size == 0 || record.regionCount >= HalSystem::AppRecord::kMaxRegions) return;
    record.regions[record.regionCount++] = {link, addr, size};
  };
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
"""
DESCRIBE_NEW = """void describeLoad(const bobo::appabi::Module& elf, const uint8_t* image, HalSystem::AppRecord& record) {
  bobo::appabi::regions(elf, image, [&record](const uint32_t link, const uint32_t addr, const uint32_t size) {
    if (size == 0 || record.regionCount >= HalSystem::AppRecord::kMaxRegions) return;
    record.regions[record.regionCount++] = {link, addr, size};
  });
}
"""

HDR_FWD_OLD = "struct esp_elf;\n"
HDR_INCLUDE_OLD = "#include <bobo/os.h>\n"
HDR_INCLUDE_NEW = "#include <bobo/appabi.h>\n#include <bobo/os.h>\n"

NAME_RULES = [
    (re.compile(r'\bnew \(std::nothrow\) esp_elf_t\{\}'), 'new (std::nothrow) bobo::appabi::Module{}', 'esp_elf_t'),
    (re.compile(r'\besp_elf_init\('), 'bobo::appabi::init(', 'esp_elf_init'),
    (re.compile(r'\besp_elf_relocate\('), 'bobo::appabi::relocate(', 'esp_elf_relocate'),
    (re.compile(r'\besp_elf_deinit\('), 'bobo::appabi::deinit(', 'esp_elf_deinit'),
    (re.compile(r'\bself->elf_->entry\('), 'bobo::appabi::entry(*self->elf_)(', 'elf_->entry'),
    (re.compile(r'(?<!::)\bElfVerdict::'), 'bobo::appabi::Verdict::', 'ElfVerdict'),
    (re.compile(r'\bconst ElfVerdict verdict\b'), 'const bobo::appabi::Verdict verdict', 'ElfVerdict'),
    (re.compile(r'(?<!::)\bcheckElf\('), 'bobo::appabi::check(', 'checkElf'),
]
HDR_RULES = [
    (re.compile(r'std::unique_ptr<esp_elf> elf_;'), 'std::unique_ptr<bobo::appabi::Module> elf_;', 'unique_ptr<esp_elf>'),
]


def read(path):
    raw = open(path, 'rb').read().decode('utf-8')
    crlf = '\r\n' in raw
    return raw.replace('\r\n', '\n'), crlf


def write(path, text, crlf):
    data = text.replace('\n', '\r\n') if crlf else text
    open(path, 'wb').write(data.encode('utf-8'))


def edit_blocks(text, blocks, report, name):
    for old, new, what in blocks:
        if old in text:
            text = text.replace(old, new, 1)
            report.append(f'{name}: {what}: rewritten')
        elif new in text:
            report.append(f'{name}: {what}: already done')
        else:
            report.append(f'{name}: {what}: NOT FOUND (source changed: update the script)')
    return text


def edit_names(text, rules, report, name):
    for rx, repl, what in rules:
        text, n = rx.subn(repl, text)
        if n:
            report.append(f'{name}: {what}: {n} replaced')
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('tree')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    a = ap.parse_args()
    report, changed = [], 0
    for rel, blocks, rules in (
            (CPP, [(INCLUDE_OLD, INCLUDE_NEW, 'loader includes'), (ARCH_BLOCK_OLD, ARCH_BLOCK_NEW, 'checkElf/machineName'),
                   (DESCRIBE_OLD, DESCRIBE_NEW, 'describeLoad')], NAME_RULES),
            (HDR, [(HDR_FWD_OLD, '', 'struct esp_elf forward declaration')], HDR_RULES)):
        path = os.path.join(a.tree, rel)
        text, crlf = read(path)
        new = edit_blocks(text, blocks, report, rel)
        if rel == HDR and '#include <bobo/appabi.h>' not in new:
            if HDR_INCLUDE_OLD in new:
                new = new.replace(HDR_INCLUDE_OLD, HDR_INCLUDE_NEW, 1)
                report.append(f'{rel}: #include <bobo/appabi.h>: added')
        new = edit_names(new, rules, report, rel)
        leftover = [w for w in ('esp_elf', 'elf32_', 'ElfVerdict', 'checkElf', 'kElfMachine')
                    if re.search(r'\b' + w, re.sub(r'#if 0\n.*?#endif\n', '', new, flags=re.S))]
        if leftover:
            report.append(f'{rel}: still names {", ".join(leftover)} (outside the #if 0 anchor)')
        if new != text:
            changed += 1
            if not a.dry_run:
                write(path, new, crlf)
    report.append(f'{changed} file(s) changed')
    out = '\n'.join(report) + '\n'
    print(out, end='')
    if a.report:
        open(a.report, 'w', encoding='utf-8').write(out)


if __name__ == '__main__':
    main()
