"""bobo-hal Arduino codemod (part 3c): Arduino's clock calls in shared code -> <bobo/time.h>.

  millis() -> bobo::time::millis()      micros() -> bobo::time::micros()
  delay(x) -> bobo::time::delay(x)      delayMicroseconds(x) -> bobo::time::delayMicroseconds(x)

ESP32: bobo::time's four are using-declarations of Arduino's own esp32-hal.h functions (lib/bobo-hal/esp32/
bobo_backend/time.h), so every converted call is the same call to the same function - the firmware must not change.
Code only (comments and string literals masked, bobo_hal_codemod.mask); a name preceded by a type or another
identifier (`void delay(`), by `.`, `->` or `::` is not a call of Arduino's and is left (shared code declares none
of the four itself - checked when this script was written). <bobo/time.h> is added keeping the file's line count
(__LINE__ in assert()): into the blank line after the include block, else right after the first #include with the
next blank line of the include region dropped; files where neither works are reported. Skips the ESP32
implementation libraries (lib/hal, lib/Logging, lib/bobo-hal, lib/UsbHostIdf). Idempotent, keeps line endings.

usage: python -I scripts/bobo_clock_codemod.py <root> [--dry-run] [--report FILE]
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bobo_arduino_codemod as ard  # noqa: E402  (ensure_include_same_lines, _prev_token, USE_KEYWORDS)
import bobo_hal_codemod as hal  # noqa: E402  (mask)

HEADER = 'bobo/time.h'
NAMES = ('millis', 'micros', 'delay', 'delayMicroseconds')
CALL_RE = re.compile(r'(?<![\w.:>])(' + '|'.join(NAMES) + r')\s*\(')
INCLUDE_RE = re.compile(r'^[ \t]*#[ \t]*include\b[^\n]*\n', re.M)
HAS_HEADER = re.compile(r'^[ \t]*#[ \t]*include[ \t]*<' + re.escape(HEADER) + '>', re.M)
SKIP = ('lib/hal/', 'lib/Logging/', 'lib/bobo-hal/', 'lib/UsbHostIdf/')
EXTS = ('.cpp', '.h', '.hpp', '.cc')


def add_include(text):
    """Returns (text, extra lines)."""
    if HAS_HEADER.search(text):
        return text, 0
    new = ard.ensure_include_same_lines(text, HEADER)
    extra = new.count('\n') - text.count('\n')
    if not extra:
        return new, 0
    # After the first top-level #include, dropping the next blank line before the first line of code.
    code = hal.mask(text)
    depth = 0
    first = None
    for m in re.finditer(r'^[^\n]*\n?', code, re.M):
        s = m.group(0).strip()
        if s.startswith('#'):
            kw = re.match(r'#\s*(\w+)', s)
            kw = kw.group(1) if kw else ''
            if kw in ('if', 'ifdef', 'ifndef'):
                depth += 1
            elif kw == 'endif':
                depth -= 1
            elif kw == 'include' and depth == 0 and first is None:
                first = m.end()
        elif s:
            break
    if first is None:
        return new, extra
    cand = text[:first] + f'#include <{HEADER}>\n' + text[first:]
    ccode = hal.mask(cand)
    i = first + len(f'#include <{HEADER}>\n')
    while i < len(cand):
        j = cand.find('\n', i)
        if j < 0:
            break
        line = ccode[i:j].strip()
        if not line:
            return cand[:i] + cand[j + 1:], 0
        if not line.startswith('#'):
            break
        i = j + 1
    return new, extra


def convert(text):
    code = hal.mask(text)
    out, last, n = [], 0, 0
    for m in CALL_RE.finditer(code):
        prev = ard._prev_token(code, m.start())
        if prev and re.match(r'[A-Za-z_]\w*$', prev) and prev not in ard.USE_KEYWORDS:
            continue
        out.append(text[last:m.start()])
        out.append('bobo::time::' + m.group(1))
        last = m.start() + len(m.group(1))
        n += 1
    if not n:
        return text, 0, 0
    out.append(text[last:])
    new, extra = add_include(''.join(out))
    return new, n, extra


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    a = ap.parse_args()
    lines, files, changes, moved = [], 0, 0, 0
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
                moved += 1 if extra else 0
                lines.append(f'{rel}: {n} change(s)' + (f'  [+{extra} line(s): no blank line in the include region]'
                                                        if extra else ''))
                if not a.dry_run:
                    out = new.replace('\n', '\r\n') if crlf else new
                    with open(full, 'wb') as f:
                        f.write(out.encode('utf-8'))
    lines.append(f'clock_codemod: {files} file(s) changed, {changes} change(s), {moved} file(s) +1 line' +
                 (' (dry run)' if a.dry_run else ''))
    print('\n'.join(lines))
    if a.report:
        with open(a.report, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
