"""bobo-hal Arduino codemod (parts 3a, 3b): Arduino's ESP object -> <bobo/sys.h>.

  ESP.getFreeHeap()     -> bobo::sys::free_heap()         (3a)
  ESP.getMaxAllocHeap() -> bobo::sys::max_alloc_heap()    (3a)
  ESP.restart()         -> bobo::sys::restart()           (3a)
  ESP.getPsramSize()    -> bobo::sys::psram_size()        (3b)
  ESP.getFreePsram()    -> bobo::sys::free_psram()        (3b)
  ESP.getMaxAllocPsram() -> bobo::sys::max_alloc_psram()  (3b)
  ESP.getFlashChipSize() -> bobo::sys::flash_size()       (3b)
  ESP.getEfuseMac()     -> bobo::sys::efuse_mac()         (3b)
  ESP.getChipModel()    -> bobo::sys::chip_model()        (3b)
  ESP.getChipRevision() -> bobo::sys::chip_revision()     (3b)

The ESP32 backend of each is that very call, always inlined (lib/bobo-hal/esp32/bobo_backend/sys.h), so the firmware
must not change (the types are Arduino's); SiFli implements them. Only code is edited
(comments and string literals are masked, bobo_hal_codemod.mask). After 3b no ESP.* call is left in shared code. Each edited file gets `#include <bobo/sys.h>` in its top include block, taking the blank line after the
block so that the file keeps its line count (__LINE__ in assert() stays; files where it cannot are listed).
Skips the ESP32 implementation libraries (lib/hal, lib/Logging, lib/bobo-hal, lib/UsbHostIdf) and freeink-sdk.
Idempotent, keeps line endings.

usage: python -I scripts/bobo_sys_codemod.py <root> [--dry-run] [--report FILE]
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bobo_arduino_codemod as ard  # noqa: E402  (ensure_include_same_lines)
import bobo_hal_codemod as hal  # noqa: E402  (mask)

CALLS = {
    'getFreeHeap': 'bobo::sys::free_heap()',
    'getMaxAllocHeap': 'bobo::sys::max_alloc_heap()',
    'restart': 'bobo::sys::restart()',
    'getPsramSize': 'bobo::sys::psram_size()',
    'getFreePsram': 'bobo::sys::free_psram()',
    'getMaxAllocPsram': 'bobo::sys::max_alloc_psram()',
    'getFlashChipSize': 'bobo::sys::flash_size()',
    'getEfuseMac': 'bobo::sys::efuse_mac()',
    'getChipModel': 'bobo::sys::chip_model()',
    'getChipRevision': 'bobo::sys::chip_revision()',
}
CALL_RE = re.compile(r'(?<![\w.:>])ESP\s*\.\s*(' + '|'.join(CALLS) + r')\s*\(\s*\)')
SKIP = ('lib/hal/', 'lib/Logging/', 'lib/bobo-hal/', 'lib/UsbHostIdf/')
EXTS = ('.cpp', '.h', '.hpp', '.cc')


def convert(text):
    code = hal.mask(text)
    out, last, n = [], 0, 0
    for m in CALL_RE.finditer(code):
        out.append(text[last:m.start()])
        out.append(CALLS[m.group(1)])
        last = m.end()
        n += 1
    if not n:
        return text, 0, 0
    out.append(text[last:])
    new = ''.join(out)
    before = new.count('\n')
    new = ard.ensure_include_same_lines(new, 'bobo/sys.h')
    return new, n, new.count('\n') - before


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    a = ap.parse_args()
    lines, files, changes = [], 0, 0
    for base in ('src', 'lib'):
        for dirpath, _, names in os.walk(os.path.join(a.root, base)):
            for name in sorted(names):
                if not name.endswith(EXTS):
                    continue
                full = os.path.join(dirpath, name)
                rel = os.path.relpath(full, a.root).replace('\\', '/')
                if rel.startswith(SKIP):
                    continue
                with open(full, 'rb') as f:
                    raw = f.read().decode('utf-8')
                crlf = '\r\n' in raw
                text = raw.replace('\r\n', '\n')
                new, n, extra = convert(text)
                if not n:
                    continue
                files += 1
                changes += n
                lines.append(f'{rel}: {n} change(s)' + (f'  [+{extra} line(s): no blank line after the include block]'
                                                        if extra else ''))
                if not a.dry_run:
                    out = new.replace('\n', '\r\n') if crlf else new
                    with open(full, 'wb') as f:
                        f.write(out.encode('utf-8'))
    lines.append(f'sys_codemod: {files} file(s) changed, {changes} change(s)' + (' (dry run)' if a.dry_run else ''))
    print('\n'.join(lines))
    if a.report:
        with open(a.report, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
