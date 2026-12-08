"""bobo-hal Arduino codemod (part 1): hub headers stop handing the Arduino API to everything that includes them.

A hub header (HUBS, e.g. src/activities/Activity.h) includes <Logging.h> only to log; Logging.h brings Arduino.h,
and through the hub every file that includes it - directly or through other project headers - silently gets the
Arduino API. A portable-code inventory found 85 translation
units blocked this way through Activity.h alone, 51 of which use nothing from Arduino themselves.

This script, for each hub:
 1. switches the hub's <Logging.h> to <bobo/log.h>, adding the standard headers the hub's own code uses (the same
    rule as bobo_hal_codemod.py's log pass);
 2. takes the translation units that reach the hub (through project headers) and every project file they include
    (transitively): each of those files whose own code uses something Arduino.h provides (bobo_hal_codemod's
    ARDUINO_ID; comments and strings masked) and that does not include <Arduino.h> or <Logging.h> itself gets an
    explicit `#include <Arduino.h>`;
 3. files of that set listed in FIXUPS get the standard headers a compile showed missing once Arduino.h stopped
    arriving through the hub (--std: every file of the set gets every standard header its own code uses and does
    not include - correct but large churn).
On ESP32 every translation unit still sees the same headers (only the order changes), so the code must not change:
check with the two-board build, symdiff and the S3 object comparison (tools/hotobj.ps1), as for every step.
Idempotent (a second run changes nothing), keeps each file's line endings, reruns cleanly after merges. Keeps each
file's line count where the include block is followed by a blank line (that blank line takes the new #include), so
__LINE__ does not move (files where it cannot are flagged in the report).

usage: python -I scripts/bobo_arduino_codemod.py <root> [--dry-run] [--report FILE] [--hub REL ...]
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bobo_hal_codemod as hal  # noqa: E402  (mask, walk, ARDUINO_ID, STD_HEADERS, ensure_include, LOGGING_INCLUDE)

HUBS = ['src/activities/Activity.h']
# Rule 3 is applied only where a compile showed a standard header missing once the hub stopped bringing Arduino.h
# (file -> headers); --std applies it to every file of the closure instead (large, harmless churn).
FIXUPS = {}
INCLUDE_RE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*([<"])([^>"]+)[>"]', re.M)
ARDUINO_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"](?:Arduino|Logging)\.h[>"]', re.M)

# Which names make a file need Arduino.h (rule 2). bobo_hal_codemod's ARDUINO_ID is wider than the Arduino API: it
# also matches ESP-IDF names (esp_* / ESP_* / IRAM_ATTR / xPortGetCoreID - a file using them includes the IDF header
# itself, e.g. CryptoPsa.h <esp_idf_version.h>, WeReadHttpClient.h <esp_http_client.h>), <cmath> functions (BoboLua.h's
# virtual log(...)) and a bare F (Memory.h's template parameter). Taken as is, rule 2 put <Arduino.h> into portable
# library headers (lib/Memory/Memory.h -> test/gfx_primitives no longer compiled). So: F counts only
# as the F("...") macro, those families are not Arduino, a name declared by an Arduino core header the file includes
# itself (<Print.h>, <WString.h>, ...) is satisfied, and a forward-declared class (class Print;) needs no header.
NOT_ARDUINO = re.compile(r'(?:esp_\w+|ESP_\w+|IRAM_ATTR|xPortGetCoreID|log|log10|log2|sin|cos|tan|atan|atan2|exp|sqrt|pow|'
                         r'fabs|fmod|floor|ceil|trunc|lround|hypot|fmin|fmax|isnan|isinf|round)')
CORE_HEADERS = {
    'Print.h': {'Print', 'Printable'}, 'Printable.h': {'Printable'}, 'WString.h': {'String', 'StringSumHelper', 'F'},
    'Stream.h': {'Stream', 'Print', 'Printable', 'String'}, 'IPAddress.h': {'IPAddress', 'Printable', 'String'},
    'Client.h': {'Client', 'Stream', 'Print', 'IPAddress'}, 'Wire.h': {'Wire', 'TwoWire'},
    'SPI.h': {'SPI', 'SPIClass', 'SPISettings'},
}


# A word before the match that makes it a declared name, not a use of the Arduino one: `uint64_t byte = 0`
# (LocalDecoder.h), `comic::Tone tone() const` (ComicReaderActivity.h). Keywords that may precede a real use:
USE_KEYWORDS = {'return', 'else', 'do', 'case', 'throw', 'sizeof', 'new', 'delete', 'co_return', 'co_await', 'co_yield',
                'const', 'static', 'volatile', 'constexpr', 'inline', 'extern', 'typedef', 'using', 'virtual', 'explicit',
                'friend', 'mutable', 'thread_local', 'typename', 'decltype', 'noexcept', 'operator', 'template'}


def _prev_token(code, pos):
    i = pos - 1
    while i >= 0 and code[i] in ' \t\r\n':
        i -= 1
    if i < 0:
        return ''
    if code[i].isalnum() or code[i] == '_':
        j = i
        while j >= 0 and (code[j].isalnum() or code[j] == '_'):
            j -= 1
        return code[j + 1:i + 1]
    if code[i] == ':' and i > 0 and code[i - 1] == ':':
        return '::'
    if code[i] == '>' and i > 0 and code[i - 1] == '-':
        return '->'
    return code[i]


def arduino_names(text, code):
    """The Arduino API names a file's own code uses that nothing it includes itself declares."""
    names = set()
    for m in hal.ARDUINO_ID.finditer(code):
        tok = re.match(r'\w+', m.group(0)).group(0)
        if NOT_ARDUINO.fullmatch(tok):
            continue
        if tok == 'F' and not re.match(r'\s*\(', code[m.end():m.end() + 8]) and not m.group(0).endswith('('):
            continue
        prev = _prev_token(code, m.start())
        if prev in ('::', '.', '->', 'class', 'struct', 'enum', 'union', 'namespace'):
            continue  # qualified / member name (WeReadSkill::Client) or a declaration of its own
        if re.fullmatch(r'[A-Za-z_]\w*', prev or '!') and prev not in USE_KEYWORDS:
            continue  # `uint64_t byte = 0`, `comic::Tone tone() const`: a name being declared
        if re.search(r'\b(?:class|struct|union|enum(?:\s+class)?)\s+' + tok + r'\b|\busing\s+' + tok + r'\s*=', code):
            continue  # the file's own type / alias of that name (PsramString.h: using String = std::basic_string...)
        if not m.group(0).endswith('(') and re.match(r'\s*(?:,|}|=(?!=))', code[m.end():m.end() + 4]):
            continue  # an enumerator or a declared name (KOReaderSettingsActivity.h: enum Kind { Server, ... })
        names.add(tok)
    incs = {os.path.basename(m.group(2)) for m in INCLUDE_RE.finditer(text)}
    for header, declared in CORE_HEADERS.items():
        if header in incs:
            names -= declared
    if any(m.group(2) == 'bobo/text.h' for m in INCLUDE_RE.finditer(text)):
        names -= {'String', 'StringSumHelper', 'F', 'Print', 'Printable', 'Stream'}  # cut 2: <bobo/text.h>
    if 'WiFi.h' in incs:
        names = {n for n in names if not n.startswith('WiFi') and n not in ('IPAddress', 'String', 'Print', 'Stream',
                                                                               'Client', 'Server', 'Udp')}
    return {n for n in names if not re.search(r'\b(?:class|struct)\s+' + n + r'\s*;', code)}


def include_dirs(root):
    dirs = [os.path.join(root, 'src')]
    lib = os.path.join(root, 'lib')
    for name in sorted(os.listdir(lib)):
        base = os.path.join(lib, name)
        if os.path.isdir(base):
            dirs += [d for d in (base, os.path.join(base, 'src'), os.path.join(base, 'include')) if os.path.isdir(d)]
    return dirs


def resolve(root, rel, kind, name, dirs, known):
    """Project file (rel path) an #include names, or None for system / toolchain / SDK headers."""
    cands = []
    if kind == '"':
        cands.append(os.path.normpath(os.path.join(root, os.path.dirname(rel), name)))
    cands += [os.path.normpath(os.path.join(d, name)) for d in dirs]
    for c in cands:
        r = os.path.relpath(c, root).replace('\\', '/')
        if r in known:
            return r
    return None


def std_needed(text, code):
    includes = set(re.findall(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', text, re.M))
    return sorted({h for p, h in hal.STD_HEADERS if re.search(p, code) and h not in includes})


def ensure_include_same_lines(text, header):
    """hal.ensure_include, then give the line back: the blank line right after the inserted #include is dropped,
    so every line below keeps its number (__LINE__ in assert() - ActivityManager.cpp's RenderLock / render task are
    hot-path functions - and the line constants of the S3 object comparison stay as they were). A file with no
    blank line there keeps the extra line; it is listed in the report."""
    new = hal.ensure_include(text, header)
    extra = new.count('\n') - text.count('\n')
    m = re.search(r'^#include <' + re.escape(header) + r'>\n', new, re.M)
    if m:
        pos = m.end()
        while extra > 0 and new.startswith('\n', pos):
            new = new[:pos] + new[pos + 1:]
            extra -= 1
    return new


def add_std(text, headers):
    for h in headers:
        text = ensure_include_same_lines(text, h)
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('root')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--report')
    ap.add_argument('--hub', action='append')
    ap.add_argument('--std', action='store_true', help='rule 3 for every file of the closure (default: FIXUPS only)')
    opt = ap.parse_args()
    root = opt.root
    hubs = opt.hub or HUBS
    files = {rel: path for path, rel in hal.walk(root)}
    texts, eols = {}, {}
    for rel, path in files.items():
        with open(path, 'rb') as f:
            t = f.read().decode('utf-8')
        eols[rel] = '\r\n' if '\r\n' in t else '\n'
        texts[rel] = t.replace('\r\n', '\n')
    dirs = include_dirs(root)
    known = set(files)
    graph = {}
    for rel, t in texts.items():
        code = hal.mask(t)  # an #include inside a comment is blanked there and does not count
        deps = set()
        for m in INCLUDE_RE.finditer(t):
            if '#' not in code[m.start():m.end()]:
                continue
            r = resolve(root, rel, m.group(1), m.group(2), dirs, known)
            if r:
                deps.add(r)
        graph[rel] = deps
    rev = {}
    for a, deps in graph.items():
        for b in deps:
            rev.setdefault(b, set()).add(a)

    changed, notes, all_tus = {}, [], set()
    for hub in hubs:
        if hub not in texts:
            notes.append(f'hub {hub}: not found')
            continue
        # files that reach the hub
        reach, stack = {hub}, [hub]
        while stack:
            for p in rev.get(stack.pop(), ()):
                if p not in reach:
                    reach.add(p)
                    stack.append(p)
        tus = sorted(r for r in reach if r.endswith('.cpp'))
        all_tus.update(tus)
        closure, stack = set(tus), list(tus)
        while stack:
            for d in graph.get(stack.pop(), ()):
                if d not in closure:
                    closure.add(d)
                    stack.append(d)
        # 1. the hub itself
        t = changed.get(hub, texts[hub])
        code = hal.mask(t)
        m = hal.LOGGING_INCLUDE.search(t)
        if m and code[m.start():m.end(1)] == m.group(1):
            if hal.ARDUINO_ID.search(code):
                notes.append(f'hub {hub}: its own code uses Arduino names ({hal.ARDUINO_ID.search(code).group(0)[:20]}); '
                             'left alone')
            else:
                t = t[:m.start()] + m.group(1) + '<bobo/log.h>' + t[m.end():]
                t = add_std(t, std_needed(t, hal.mask(t)))
                changed[hub] = t
        notes.append(f'hub {hub}: {len(tus)} translation units reach it; {len(closure)} files in their include closure')
        # 2./3. the files the switch can affect
        for rel in sorted(closure - {hub}):
            t = changed.get(rel, texts[rel])
            code = hal.mask(t)
            if ARDUINO_INCLUDE.search(code):
                continue  # gets Arduino.h itself
            if arduino_names(t, code):
                new = ensure_include_same_lines(t, 'Arduino.h')
            elif opt.std or rel in FIXUPS:
                new = add_std(t, FIXUPS.get(rel) or std_needed(t, code))
            else:
                continue
            if new != t:
                changed[rel] = new
    out = [f'arduino_codemod: {len(changed)} file(s) changed{" (dry run)" if opt.dry_run else ""}', ''] + notes + ['']
    for rel in sorted(changed):
        added = sorted(set(re.findall(r'#include <([^>]+)>', changed[rel])) -
                       set(re.findall(r'#include <([^>]+)>', texts[rel])))
        moved = changed[rel].count('\n') - texts[rel].count('\n')
        out.append(f'{rel}: +{" +".join(added) if added else "(include swapped)"}' +
                   (f'  [+{moved} line(s): no blank line after the include block]' if moved else ''))
        if not opt.dry_run:
            with open(files[rel], 'wb') as f:
                f.write(changed[rel].replace('\n', eols[rel]).encode('utf-8'))
    out += ['', 'translation units that reach a hub (compile-check these after a run):'] + \
        [f'  {r}' for r in sorted(all_tus)]
    report = '\n'.join(out) + '\n'
    if opt.report:
        with open(opt.report, 'w', encoding='utf-8') as f:
            f.write(report)
    print('\n'.join(out[:3 + len(notes)]))


if __name__ == '__main__':
    main()
