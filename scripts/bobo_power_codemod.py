"""bobo-hal power codemod (part 2): HalPowerManager::Lock -> bobo::power::Constraint.

  HalPowerManager::Lock name;   ->   bobo::power::Constraint name("<why>");

`why` names the holder for the backend's diagnostics (WHY, per file; default "lock"); the tier is the default
T0_Active (full speed, what the Lock means). ESP32: Constraint *is* a HalPowerManager::Lock (same size; its
constructor and destructor are the Lock's two calls; `why` and the tier generate no code - <bobo_backend/power.h>),
so the firmware must not change, the render task in ActivityManager.cpp included (hot path). SiFli: rt_pm_request /
rt_pm_release (already its HalPowerManager::Lock). Code only (comments/strings masked); <bobo/power.h> goes into the
blank line after the include block so line numbers stay (ActivityManager.cpp's asserts). Only declarations of a
named Lock are rewritten; anything else mentioning the Lock is reported. Idempotent, keeps line endings.

usage: python -I scripts/bobo_power_codemod.py <root> [--dry-run] [--report FILE]
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bobo_arduino_codemod as ard  # noqa: E402  (ensure_include_same_lines)
import bobo_hal_codemod as hal  # noqa: E402  (mask)

WHY = {
    'src/activities/ActivityManager.cpp': 'render',
    'src/activities/settings/SupportActivity.cpp': 'support',
    'src/main.cpp': 'enterDeepSleep',
}
DECL_RE = re.compile(r'\bHalPowerManager\s*::\s*Lock\s+([A-Za-z_]\w*)\s*;')
ANY_RE = re.compile(r'\bHalPowerManager\s*::\s*Lock\b')
SKIP = ('lib/hal/', 'lib/Logging/', 'lib/bobo-hal/', 'lib/UsbHostIdf/')
EXTS = ('.cpp', '.h', '.hpp', '.cc')


def convert(rel, text):
    code = hal.mask(text)
    out, last, n = [], 0, 0
    why = WHY.get(rel, 'lock')
    for m in DECL_RE.finditer(code):
        out.append(text[last:m.start()])
        out.append(f'bobo::power::Constraint {m.group(1)}("{why}");')
        last = m.end()
        n += 1
    new = ''.join(out) + text[last:] if n else text
    left = len(ANY_RE.findall(hal.mask(new)))
    if n:
        new = add_power_include(new)
    return new, n, left, new.count('\n') - text.count('\n')


HPM_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*<HalPowerManager\.h>[^\n]*\n', re.M)
POWER_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*<bobo/power\.h>', re.M)


def add_power_include(text):
    """<bobo/power.h> right after the file's <HalPowerManager.h> (which stays: other uses of powerManager keep
    working on every backend), then the next blank line of the include region is dropped, so every line of code
    keeps its number. Without a <HalPowerManager.h> line: bobo_arduino_codemod's same-line rule."""
    if POWER_INCLUDE.search(text):
        return text
    m = HPM_INCLUDE.search(text)
    if not m:
        return ard.ensure_include_same_lines(text, 'bobo/power.h')
    pos = m.end()
    text = text[:pos] + '#include <bobo/power.h>\n' + text[pos:]
    code = hal.mask(text)
    i = pos + len('#include <bobo/power.h>\n')
    while i < len(text):
        j = text.find('\n', i)
        if j < 0:
            break
        line = code[i:j].strip()
        if not line:
            return text[:i] + text[j + 1:]  # the blank line goes
        if not line.startswith('#'):
            break  # real code: keep the extra line (reported)
        i = j + 1
    return text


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
                new, n, left, extra = convert(rel, text)
                if left:
                    lines.append(f'{rel}: {left} other use(s) of HalPowerManager::Lock left as they are')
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
    lines.append(f'power_codemod: {files} file(s) changed, {changes} change(s)' + (' (dry run)' if a.dry_run else ''))
    print('\n'.join(lines))
    if a.report:
        with open(a.report, 'w', encoding='utf-8') as f:
            f.write('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
