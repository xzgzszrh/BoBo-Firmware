#!/usr/bin/env python3
"""bobo-hal input codemod: move BoBo's own firmware code (src/, lib/) from HalGPIO (lib/hal, the ESP32 owner of
freeink-sdk InputManager) onto bobo-hal's <bobo/input.h>.

The mechanical part of the migration is this script, not hand edits, so it can
be re-run after other branches merge (drop the output commit, merge, run again). Companion of
scripts/bobo_hal_codemod.py (os / mem / log) and scripts/bobo_storage_codemod.py; the three touch different
identifiers and can run in any order.

  python -I scripts/bobo_input_codemod.py <checkout> [--dry-run] [--report FILE]

Properties (as the os/mem/log and storage codemods)
- Only the patterns below are rewritten; comments, string/char literals and #include targets are never
  touched (matching runs on a same-length masked copy of the source). Line endings and the number of lines
  of every file are preserved (an include line is replaced by one include line), so __LINE__ in asserts and
  logs does not move.
- Idempotent: a second run over its own output changes nothing.
- Every replacement names the same function / type / constant through bobo-hal: on ESP32 bobo::input::X() is an
  always-inline forwarder to ::gpio.X(), bobo::input::Device is HalGPIO, bobo::input::BTN_* are HalGPIO's
  values, bobo::input::boardHasTouch/HomeKey() are BoardConfig::hasTouch/hasHomeKey() - the generated code is the
  same (tools/symdiff.py on the whole ELF, tools/disasm_cmp.py on the hot paths).

What is rewritten
  gpio.<method>(            -> bobo::input::<method>(   (the HalGPIO methods in METHODS, the global `gpio` only)
  gpio  (the object itself, e.g. MappedInputManager mappedInputManager(gpio, renderer))
                            -> bobo::input::device()
  HalGPIO::BTN_*            -> bobo::input::BTN_*
  HalGPIO::WakeupReason     -> bobo::input::WakeupReason
  HalGPIO::<member> / HalGPIO::* (pointer to member) -> bobo::input::Device::<member> / ::*
  HalGPIO (the type)        -> bobo::input::Device
  BoardConfig::hasTouch()   -> bobo::input::boardHasTouch()
  BoardConfig::hasHomeKey() -> bobo::input::boardHasHomeKey()
  #include <HalGPIO.h>      -> #include <bobo/input.h> once nothing in the file names HalGPIO any more
  #include <BoardConfig.h>  -> #include <bobo/input.h> in a file whose only BoardConfig use was hasTouch/hasHomeKey
                               (no BoardConfig:: and no FREEINK_* board macro left)
In files where `gpio` is a member or parameter (MEMBER_GPIO_FILES, or a `HalGPIO& gpio` declaration) the name
`gpio` is left alone - there it is the Device reference, not the global.
Not rewritten (listed in the report): lib/hal (the ESP32 implementation behind bobo::input: HalGPIO itself,
HalPowerManager::startDeepSleep(HalGPIO&), HalDisplay's wake check), lib/GfxRenderer (display),
other BoardConfig:: uses (board identity, pins - not input), freeink-sdk (submodule).
"""
import argparse
import os
import re

# ----------------------------------------------------------------------------------------------- scope
EXTS = ('.cpp', '.h', '.hpp')
EXCLUDE_DIRS = {
    'lib/bobo-hal': 'the HAL itself',
    'lib/hal': 'the ESP32 implementation behind bobo::input (HalGPIO, HalPowerManager, HalDisplay wake check)',
    'lib/GfxRenderer': 'display (step 3, HAL-2): GfxRenderer.cpp includes HalGPIO.h without using it',
    'lib/expat': 'vendored third-party', 'lib/miniz': 'vendored third-party', 'lib/opus': 'vendored third-party',
    'lib/uzlib': 'vendored third-party', 'lib/elf_loader': 'vendored third-party (Espressif elf_loader)',
    'lib/UsbHostIdf': 'deferred: ESP-IDF USB host stack (ESP-DEPENDENCIES section 2)',
    'lib/Cellular': 'deferred: 4G module', 'src/camera': 'deferred: UVC camera / USB host',
}
EXCLUDE_FILES = {
    'src/network/Cellular.cpp': 'deferred: 4G module',
}
# `gpio` is a member / parameter (the Device reference) in these files, not the global object.
MEMBER_GPIO_FILES = {
    'src/MappedInputManager.h': 'HalGPIO& gpio member',
    'src/MappedInputManager.cpp': 'HalGPIO& gpio member',
}

METHODS = ('begin', 'update', 'isPressed', 'wasPressed', 'wasReleased', 'wasAnyPressed', 'wasAnyReleased',
           'getHeldTime', 'getPowerButtonHeldTime', 'rawInputActive', 'hasTouch', 'hasHomeKey', 'hasEdgeSideButtons',
           'wasTouchActivity', 'lastTouchHeldMs', 'isUsbConnected', 'wasUsbStateChanged',
           'setSharedConfirmPowerShortPressEmitsPower', 'verifyPowerButtonWakeup', 'getWakeupReason', 'devPress')
KEYS = ('BACK', 'CONFIRM', 'LEFT', 'RIGHT', 'UP', 'DOWN', 'POWER')

NB = r'(?<![\w.>:])'  # not part of a longer name or a member / qualified access
GPIO_RULES = [
    (re.compile(NB + r'gpio\s*\.\s*(' + '|'.join(METHODS) + r')\b(?=\s*\()'), r'bobo::input::\1'),
    # the object itself, as an argument / initializer (not a member access, not a call, not a declaration)
    (re.compile(NB + r'gpio\b(?=\s*[,)])'), 'bobo::input::device()'),
]
TYPE_RULES = [
    (re.compile(NB + r'HalGPIO\s*::\s*BTN_(' + '|'.join(KEYS) + r')\b'), r'bobo::input::BTN_\1'),
    (re.compile(NB + r'HalGPIO\s*::\s*WakeupReason\b'), 'bobo::input::WakeupReason'),
    (re.compile(NB + r'HalGPIO\s*::\s*\*'), 'bobo::input::Device::*'),
    (re.compile(NB + r'HalGPIO\s*::\s*(\w+)\b'), r'bobo::input::Device::\1'),
    (re.compile(NB + r'HalGPIO\b(?!\s*\.)'), 'bobo::input::Device'),
]
BOARD_RULES = [
    (re.compile(NB + r'BoardConfig\s*::\s*hasTouch\s*\(\s*\)'), 'bobo::input::boardHasTouch()'),
    (re.compile(NB + r'BoardConfig\s*::\s*hasHomeKey\s*\(\s*\)'), 'bobo::input::boardHasHomeKey()'),
]
MEMBER_DECL = re.compile(r'\bHalGPIO\s*&\s*gpio\b')
INCLUDE_ANY = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)
INC_GPIO = re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"]HalGPIO\.h[>"]', re.M)
INC_BOARD = re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"]BoardConfig\.h[>"]', re.M)
STILL_GPIO = re.compile(NB + r'HalGPIO\b')
STILL_BOARD = re.compile(r'\bBoardConfig\b|\bFREEINK_\w+')
REMAIN = re.compile(NB + r'(?:HalGPIO(?:::\w+)?|InputManager(?:::\w+)?|gpio\s*\.\s*\w+|BoardConfig::has\w+)\b')


# ------------------------------------------------------------------------------------------- lexing
def mask(text):
    """Same-length copy of `text` with comments and the contents of string/char literals blanked
    (scripts/bobo_hal_codemod.py mask(), unchanged)."""
    out = list(text)
    n = len(text)

    def blank(a, b):
        for k in range(a, b):
            if out[k] != '\n':
                out[k] = ' '

    i = 0
    while i < n:
        c = text[i]
        if c == '/' and text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
        elif c == '/' and text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            blank(i, j)
            i = j
        elif c == '"':
            if i > 0 and text[i - 1] == 'R':
                m = re.match(r'"([^()\\\s]{0,16})\(', text[i:])
                if m:
                    end = text.find(')' + m.group(1) + '"', i + m.end())
                    end = n if end < 0 else end + len(m.group(1)) + 2
                    blank(i + 1, end - 1)
                    i = end
                    continue
            j = i + 1
            while j < n and text[j] != '"' and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            blank(i + 1, min(j, n))
            i = min(j + 1, n)
        elif c == "'":
            if i > 0 and text[i - 1].isalnum() and i + 1 < n and text[i + 1].isalnum():
                s = i - 1
                while s >= 0 and (text[s].isalnum() or text[s] in "_'."):
                    s -= 1
                if text[s + 1].isdigit():  # digit separator: 12'288
                    i += 1
                    continue
            j = i + 1
            while j < n and text[j] != "'" and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            blank(i + 1, min(j, n))
            i = min(j + 1, n)
        else:
            i += 1
    return ''.join(out)


def code_of(text):
    """mask() plus the targets of #include lines (so <HalGPIO.h> is not an identifier)."""
    code = list(mask(text))
    for m in INCLUDE_ANY.finditer(text):
        for k in range(m.start(1), m.end(1)):
            code[k] = ' '
    return ''.join(code)


def splice(text, edits):
    """edits: [(start, end, replacement)] on positions of `text` (non-overlapping)."""
    out, pos = [], 0
    for a, b, r in sorted(edits):
        out.append(text[pos:a])
        out.append(r)
        pos = b
    out.append(text[pos:])
    return ''.join(out)


def apply_rules(text, rules, counter):
    code = code_of(text)
    edits = []
    for pat, rep in rules:
        for m in pat.finditer(code):
            if any(a < m.end() and m.start() < b for a, b, _ in edits):
                continue
            edits.append((m.start(), m.end(), m.expand(rep)))
    counter[0] += len(edits)
    return splice(text, edits)


def replace_include(text, pattern, target, still, notes, what):
    code = code_of(text)
    m = pattern.search(text)
    if not m or code[m.start():m.end(1)] != m.group(1):  # absent, or commented out
        return text, 0
    if still.search(code):
        notes.append(f'keeps {what}: the file still names it')
        return text, 0
    if f'<{target}>' in text:  # already included elsewhere in the file: drop nothing (line count), keep it
        notes.append(f'keeps {what} next to an existing <{target}>')
        return text, 0
    return text[:m.start()] + m.group(1) + f'<{target}>' + text[m.end():], 1


# ---------------------------------------------------------------------------------------------- pass
def convert(text, rel, notes):
    n = [0]
    member_gpio = rel in MEMBER_GPIO_FILES or bool(MEMBER_DECL.search(code_of(text)))
    if member_gpio:
        notes.append('`gpio` is the Device member/parameter here: left alone')
    else:
        text = apply_rules(text, GPIO_RULES, n)
    text = apply_rules(text, TYPE_RULES, n)
    text = apply_rules(text, BOARD_RULES, n)
    text, k = replace_include(text, INC_GPIO, 'bobo/input.h', STILL_GPIO, notes, 'HalGPIO.h')
    n[0] += k
    if 'bobo::input::board' in code_of(text) and '<bobo/input.h>' not in text and not INC_GPIO.search(text):
        text, k = replace_include(text, INC_BOARD, 'bobo/input.h', STILL_BOARD, notes, 'BoardConfig.h')
        n[0] += k
    return text, n[0]


# -------------------------------------------------------------------------------------- driver
def walk(root):
    for top in ('src', 'lib'):
        for dp, dns, fns in os.walk(os.path.join(root, top)):
            rel_dir = os.path.relpath(dp, root).replace('\\', '/')
            if any(rel_dir == d or rel_dir.startswith(d + '/') for d in EXCLUDE_DIRS):
                dns[:] = []
                continue
            dns.sort()
            for fn in sorted(fns):
                if fn.endswith(EXTS):
                    rel = rel_dir + '/' + fn
                    if rel not in EXCLUDE_FILES:
                        yield os.path.join(dp, fn), rel


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    opt = ap.parse_args()
    changed, total, remaining, uses_without_include = [], 0, [], []
    for path, rel in walk(opt.root):
        with open(path, 'rb') as f:
            text = f.read().decode('utf-8')
        eol = '\r\n' if '\r\n' in text else '\n'
        text = text.replace('\r\n', '\n')
        notes = []
        new, n = convert(text, rel, notes)
        assert new.count('\n') == text.count('\n'), f'{rel}: line count changed'
        if new != text:
            total += n
            changed.append(f'{rel}: {n} change(s)')
            if not opt.dry_run:
                with open(path, 'wb') as f:
                    f.write(new.replace('\n', eol).encode('utf-8'))
        code = code_of(new)
        left = sorted({re.sub(r'\s+', '', m.group(0)) for m in REMAIN.finditer(code)})
        if rel in MEMBER_GPIO_FILES:  # gpio.<x> there is the Device member: the portable surface, not a leftover
            left = [x for x in left if not x.startswith('gpio.')]
        if left or (notes and new != text):
            remaining.append((rel, left, sorted(set(notes))))
        incs = set(INCLUDE_ANY.findall(new))
        if 'bobo::input::' in code and 'bobo/input.h' not in incs:
            uses_without_include.append(f'  {rel}')
    lines = [f'input_codemod: {len(changed)} file(s) changed, {total} change(s)'
             f'{" (dry run)" if opt.dry_run else ""}', ''] + changed
    lines += ['', 'Remaining native input identifiers / notes per file (left alone on purpose or not recognised):']
    for rel, left, notes in remaining:
        lines.append(f'  {rel}: {" ".join(left)}')
        lines += [f'      - {x}' for x in notes]
    lines += ['', 'Files that use bobo::input through another header (no direct <bobo/input.h> include):']
    lines += uses_without_include
    lines += ['', 'Excluded directories:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_DIRS.items())]
    lines += ['Excluded files:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_FILES.items())]
    lines += ['Member-gpio files:'] + [f'  {d}: {r}' for d, r in sorted(MEMBER_GPIO_FILES.items())]
    if opt.report:
        with open(opt.report, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines[:len(changed) + 2]))


if __name__ == '__main__':
    main()
