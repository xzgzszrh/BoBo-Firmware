#!/usr/bin/env python3
"""bobo-hal storage codemod: move BoBo's own firmware code (src/, lib/) from HalStorage / Arduino Preferences /
ESP-IDF NVS onto bobo-hal (<bobo/storage.h>, <bobo/kv.h>, <bobo/kv_store.h>).

The mechanical part of the migration is this script, not hand edits, so it can
be re-run after other branches merge (drop the output commit, merge, run again). Companion of
scripts/bobo_hal_codemod.py (os / mem / log); the two touch different identifiers and can run in either order.

  python -I scripts/bobo_storage_codemod.py <checkout> [--dry-run] [--report FILE]

Properties (as bobo_hal_codemod.py)
- Only the patterns below are rewritten; comments, string/char literals and #include targets are never
  touched (matching runs on a same-length masked copy of the source). Line endings and the number of lines
  of every file are preserved (an include line is replaced by one include line), so __LINE__ in asserts and
  logs does not move.
- Idempotent: a second run over its own output changes nothing.
- Every replacement names the same function / type through bobo-hal: on ESP32 bobo::storage::X is an
  always-inline forwarder to HalStorage::getInstance().X, bobo::storage::File is HalFile, kv::* are the nvs_*
  functions and kv::Store is Preferences - the generated code is the same (tools/symdiff.py on the whole ELF).

What is rewritten
  files  Storage.<method>(  -> bobo::storage::<method>(   (the HalStorage methods, METHODS below)
         HalStorage::changeCount / setChangeFilter / ChangeFilter -> bobo::storage::...
         HalFile -> bobo::storage::File; a top-level `class HalFile;` -> #include <bobo/storage_fwd.h>
         UsbDriveState -> bobo::storage::UsbDriveState
         O_WRITE / O_READ (SdFat aliases) -> O_WRONLY / O_RDONLY (the POSIX names every backend has)
         #include <HalStorage.h> -> #include <bobo/storage.h> once nothing in the file names HalStorage /
         Storage / HalFile any more
  kv     Preferences -> bobo::storage::kv::Store; #include <Preferences.h> -> <bobo/kv_store.h>
         nvs_open/close/commit/get_*/set_*/erase_key/erase_all -> bobo::storage::kv::open/...;
         nvs_handle_t / nvs_open_mode_t / NVS_READONLY / NVS_READWRITE / ESP_ERR_NVS_NOT_FOUND /
         ESP_ERR_NVS_NOT_ENOUGH_SPACE -> kv::Handle / Mode / ReadOnly / ReadWrite / kNotFound / kNoSpace;
         ESP_OK / esp_err_t inside a statement that calls kv -> kv::kOk / kv::Err; in KV_ERR_FILES (every
         esp_err_t of the file is an NVS result, checked by hand) also the rest, and esp_err_to_name -> errName;
         #include <nvs.h> -> <bobo/kv.h> once no nvs_ / NVS_ name is left.
Not rewritten (listed in the report): any other use of `Storage` (the object itself), HalStorage::StorageLock,
SdFat / SDCardManager (only inside lib/hal/HalStorage.cpp), esp_partition_* (OTA), nvs_flash_*.
"""
import argparse
import os
import re

# ----------------------------------------------------------------------------------------------- scope
EXTS = ('.cpp', '.h', '.hpp')
EXCLUDE_DIRS = {
    'lib/bobo-hal': 'the HAL itself',
    'lib/expat': 'vendored third-party', 'lib/miniz': 'vendored third-party', 'lib/opus': 'vendored third-party',
    'lib/uzlib': 'vendored third-party', 'lib/elf_loader': 'vendored third-party (Espressif elf_loader)',
    'lib/UsbHostIdf': 'deferred: ESP-IDF USB host stack (ESP-DEPENDENCIES section 2)',
    'lib/Cellular': 'deferred: 4G module', 'src/camera': 'deferred: UVC camera / USB host',
}
EXCLUDE_FILES = {
    'lib/hal/HalStorage.h': 'the ESP32 storage implementation behind bobo::storage (SdFat, lock, USB drive)',
    'lib/hal/HalStorage.cpp': 'the ESP32 storage implementation behind bobo::storage (SdFat, lock, USB drive)',
    'src/network/Cellular.cpp': 'deferred: 4G module',
}
# Files where every esp_err_t / ESP_OK / esp_err_to_name is the result of an NVS call (checked by hand), so
# all of them become kv::Err / kv::kOk / kv::errName - not only those in a statement that calls kv.
KV_ERR_FILES = {
    'src/media/EpisodeCache.cpp': 'Nvs::open() returns the nvs_open result; err/e/rc are NVS results',
    'src/util/FactoryReset.cpp': 'eraseNamespace(): err = nvs_erase_all(), logged with esp_err_to_name',
    'lib/DeviceSecret/DeviceSecret.cpp': 'err = nvs_get_blob()',
}

METHODS = ('begin', 'ready', 'prepareForDeepSleep', 'freeBytes', 'cardSectors', 'format', 'open',
           'openFileForRead', 'openFileForWrite', 'exists', 'mkdir', 'remove', 'rename', 'replaceFile', 'rmdir',
           'removeDir', 'ensureDirectoryExists', 'readFileToString', 'readFileToBuffer', 'readFile', 'writeFile',
           'readFileToStream', 'listFiles', 'beginUsbDrive', 'disconnectUsbDriveHost', 'endUsbDrive',
           'usbDriveState', 'usbDriveHostSuspended')
ARDUINO_TYPED = ('readFile', 'writeFile', 'readFileToStream', 'listFiles', 'format')
NVS_FUNCS = ('open', 'close', 'commit', 'erase_key', 'erase_all') + tuple(
    f'{op}_{t}' for op in ('get', 'set') for t in ('u8', 'i8', 'u16', 'i16', 'u32', 'i32', 'u64', 'i64', 'str', 'blob'))

NB = r'(?<![\w.>:])'  # not part of a longer name or a member / qualified access
FILE_RULES = [
    (re.compile(NB + r'Storage\s*\.\s*(' + '|'.join(METHODS) + r')\b(?=\s*\()'), r'bobo::storage::\1'),
    (re.compile(NB + r'HalStorage\s*::\s*(changeCount|setChangeFilter|ChangeFilter)\b'), r'bobo::storage::\1'),
    (re.compile(NB + r'HalFile\b'), 'bobo::storage::File'),
    (re.compile(NB + r'UsbDriveState\b'), 'bobo::storage::UsbDriveState'),
    (re.compile(NB + r'O_WRITE\b'), 'O_WRONLY'),
    (re.compile(NB + r'O_READ\b'), 'O_RDONLY'),
]
KV_RULES = [
    (re.compile(NB + r'Preferences\b'), 'bobo::storage::kv::Store'),
    (re.compile(NB + r'nvs_(' + '|'.join(NVS_FUNCS) + r')\b(?=\s*\()'), r'bobo::storage::kv::\1'),
    (re.compile(NB + r'nvs_handle_t\b'), 'bobo::storage::kv::Handle'),
    (re.compile(NB + r'nvs_open_mode_t\b'), 'bobo::storage::kv::Mode'),
    (re.compile(NB + r'NVS_READONLY\b'), 'bobo::storage::kv::ReadOnly'),
    (re.compile(NB + r'NVS_READWRITE\b'), 'bobo::storage::kv::ReadWrite'),
    (re.compile(NB + r'ESP_ERR_NVS_NOT_FOUND\b'), 'bobo::storage::kv::kNotFound'),
    (re.compile(NB + r'ESP_ERR_NVS_NOT_ENOUGH_SPACE\b'), 'bobo::storage::kv::kNoSpace'),
]
ERR_RULES = [
    (re.compile(NB + r'ESP_OK\b'), 'bobo::storage::kv::kOk'),
    (re.compile(NB + r'esp_err_t\b'), 'bobo::storage::kv::Err'),
    (re.compile(NB + r'esp_err_to_name\b(?=\s*\()'), 'bobo::storage::kv::errName'),
]
FWD_DECL = re.compile(r'^class[ \t]+HalFile[ \t]*;[ \t]*$', re.M)
INCLUDE_ANY = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]', re.M)
INC = {
    'storage': re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"]HalStorage\.h[>"]', re.M),
    'kv_store': re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"]Preferences\.h[>"]', re.M),
    'kv': re.compile(r'^([ \t]*#[ \t]*include[ \t]*)[<"]nvs\.h[>"]', re.M),
}
INC_TARGET = {'storage': 'bobo/storage.h', 'kv_store': 'bobo/kv_store.h', 'kv': 'bobo/kv.h'}
STILL_NATIVE = {
    'storage': re.compile(NB + r'(?:Storage|HalStorage|HalFile)\b'),
    'kv_store': re.compile(NB + r'Preferences\b'),
    'kv': re.compile(NB + r'(?:nvs_\w+|NVS_\w+|ESP_ERR_NVS_\w+)\b'),
}
REMAIN = re.compile(NB + r'(?:Storage|HalStorage(?:::\w+)?|HalFile|Preferences|nvs_\w+|NVS_READ\w+|ESP_ERR_NVS_\w+|'
                    r'SdFat|FsFile|SDCardManager|SdMan|oflag_t|O_AT_END|esp_partition_\w+|esp_vfs_\w+|LittleFS|'
                    r'SPIFFS|FFat)\b')
KV_CALL = re.compile(r'\bbobo::storage::kv::\w+\s*\(')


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
    """mask() plus the targets of #include lines (so <Preferences.h> is not an identifier)."""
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


def brace_depth_at(code, pos):
    return code.count('{', 0, pos) - code.count('}', 0, pos)


def statements_with_kv(code):
    """Spans of statements (between ; { } at any depth) that call bobo::storage::kv."""
    spans = []
    bounds = [-1] + [i for i, ch in enumerate(code) if ch in ';{}'] + [len(code)]
    calls = [m.start() for m in KV_CALL.finditer(code)]
    k = 0
    for a, b in zip(bounds, bounds[1:]):
        while k < len(calls) and calls[k] <= a:
            k += 1
        if k < len(calls) and calls[k] < b:
            spans.append((a + 1, b))
    return spans


# ---------------------------------------------------------------------------------------------- pass
def convert(text, rel, notes):
    n = [0]
    # forward declarations at file scope (before HalFile itself is renamed)
    code = code_of(text)
    edits = []
    for m in FWD_DECL.finditer(code):
        if brace_depth_at(code, m.start()) == 0:
            edits.append((m.start(), m.end(), '#include <bobo/storage_fwd.h>'))
        else:
            notes.append('`class HalFile;` inside a namespace or class: left alone')
    n[0] += len(edits)
    text = splice(text, edits)
    text = apply_rules(text, FILE_RULES, n)
    text = apply_rules(text, KV_RULES, n)
    # esp_err_t / ESP_OK that belong to kv
    code = code_of(text)
    spans = [(0, len(code))] if rel in KV_ERR_FILES else statements_with_kv(code)
    edits = []
    for a, b in spans:
        for pat, rep in ERR_RULES:
            for m in pat.finditer(code, a, b):
                edits.append((m.start(), m.end(), m.expand(rep)))
    n[0] += len(edits)
    text = splice(text, edits)
    # includes: the native header -> the bobo-hal one, in place, once nothing native is named any more
    for key, inc in INC.items():
        code = code_of(text)
        m = inc.search(text)
        if not m or code[m.start():m.end(1)] != m.group(1):  # absent, or commented out
            continue
        if STILL_NATIVE[key].search(code):
            notes.append(f'keeps its {key} native include: the file still names the native API')
            continue
        text = text[:m.start()] + m.group(1) + f'<{INC_TARGET[key]}>' + text[m.end():]
        n[0] += 1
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
    changed, total, remaining, arduino_typed, uses_without_include = [], 0, [], [], []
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
        left = sorted({m.group(0) for m in REMAIN.finditer(code)})
        if left or notes:
            remaining.append((rel, left, sorted(set(notes))))
        typed = sorted({m.group(1) for m in re.finditer(r'\bbobo::storage::(' + '|'.join(ARDUINO_TYPED) + r')\s*\(', code)})
        if typed:
            arduino_typed.append(f'  {rel}: {" ".join(typed)}')
        incs = set(INCLUDE_ANY.findall(new))
        if 'bobo::storage::' in code and not incs & {'bobo/storage.h', 'bobo/storage_fwd.h', 'bobo/kv.h',
                                                     'bobo/kv_store.h'}:
            uses_without_include.append(f'  {rel}')
    lines = [f'storage_codemod: {len(changed)} file(s) changed, {total} change(s)'
             f'{" (dry run)" if opt.dry_run else ""}', ''] + changed
    lines += ['', 'Remaining native storage identifiers / notes per file (left alone on purpose or not recognised):']
    for rel, left, notes in remaining:
        lines.append(f'  {rel}: {" ".join(left)}')
        lines += [f'      - {x}' for x in notes]
    lines += ['', 'Calls with Arduino types (String / Print) - ESP32 only until step 7:'] + arduino_typed
    lines += ['', 'Files that use bobo::storage through another header (no direct bobo/storage*.h / kv*.h include):']
    lines += uses_without_include
    lines += ['', 'Excluded directories:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_DIRS.items())]
    lines += ['Excluded files:'] + [f'  {d}: {r}' for d, r in sorted(EXCLUDE_FILES.items())]
    lines += ['KV_ERR_FILES (every esp_err_t is an NVS result):'] + [f'  {d}: {r}' for d, r in sorted(KV_ERR_FILES.items())]
    if opt.report:
        with open(opt.report, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines[:len(changed) + 2]))


if __name__ == '__main__':
    main()
