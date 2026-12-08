"""Check a BoBo store package (the zip `bobo pack` makes) the way the store's upload check does.

usage: python tools/pkgcheck.py <package.zip> [--json] [--board metalio_eink4|metalio_eink4plus]

A port of the BoBo website's validator (bobo-cloud src/lib/app-check/package.ts, the same issue
codes as /api/apps/check and the docs' 报错表) using only the Python standard library, plus the
device loader's ELF checks (elfcheck.py). The device's 应用商店 › 导入 runs the same rules for its
own board before it installs a package (firmware src/apps/AppImport.cpp). What only the website
knows is not checked here: whether the id belongs to another developer (slug_taken) and whether
the version is newer than the published one (version_not_newer).

Light apps ("runtime": "lua", API 7) get the store's rules too (package.ts + lua.ts): manifest (runtime / type / entry, api >= 7, three-language names, permissions a subset of
reader.open / playback / buttons / alarm / haptic), one 1-64 KiB main.lua source (no bytecode), no other
.lua files, and the lexical sandbox check (check_lua_source). From API 8 (manifest.ts): permission names
or disclosure text for both runtimes, the "reader" block, and in main.lua the three logical keys up / down /
confirm for literal bobo.buttons.claim / bind / unbind arguments (ELF apps may claim more board keys). elf/sf32lb57/app.elf (armv8m-sf32lb57, reserved) is checked by
its header only and never delivered.

Exit code 0 when no issue is an error. --json prints the report: {ok, app, boards[], issues[]}.
"""
import argparse
import io
import json
import re
import struct
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import elfcheck  # noqa: E402

LIMITS = {'package': 2 * 1024 * 1024, 'install': 2 * 1024 * 1024, 'elf': 512 * 1024, 'manifest': 8 * 1024,
          'ui': 64 * 1024, 'mcp': 32 * 1024, 'icon': 1024, 'data_files': 16, 'device_path': 64, 'zip_entries': 200,
          'unzipped': 8 * 1024 * 1024, 'name_chars': 40}
LIGHT_API = 7  # the first app API with the Lua runtime
BOARDS = {
    'metalio_eink4': {'arch': 's3', 'icon': 40, 'label': '3.97 寸'},
    'metalio_eink4plus': {'arch': 's31', 'icon': 56, 'label': '4.7 寸 Plus'},
}
# bobo-cloud src/lib/app-check/reserved.ts (firmware AppRegistry.cpp kBuiltins + website routes).
RESERVED = {'weread', 'boboread', 'journal', 'memory', 'capsules', 'pomodoro', 'weather', 'huabao', 'moments',
            'readingstats', 'assistant', 'transfer', 'store', 'store-plugin', 'bobo-store', 'new', 'docs', 'admin',
            'api', 'mcp', 'sdk'}
SAFE_PATH = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,63}(/[A-Za-z0-9][A-Za-z0-9._-]{0,63}){0,3}$')
APP_ID = re.compile(r'^[a-z0-9][a-z0-9-]{1,38}[a-z0-9]$')
SEMVER = re.compile(r'^\d+\.\d+\.\d+$')
SEGMENT = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]*$')
ELF_ENTRY = re.compile(r'^elf/(s3|s31|sf32lb57)/app\.elf$')
# Package ELF folder -> architecture id (cloud host.ts ARCHS; firmware src/apps/AppArch.h).
ARCH_IDS = {'s3': 'xtensa-esp32s3', 's31': 'riscv-esp32s31', 'sf32lb57': 'armv8m-sf32lb57'}
# Reserved: no board and no loader yet; only the ELF header is checked and nothing is delivered.
RESERVED_ARCHS = {'sf32lb57': {'machine': 40, 'isa': 'ARMv8-M'}}  # EM_ARM
ICON = re.compile(r'^icon-(\d+)\.bin$')
IGNORED = re.compile(r'(^|/)(__MACOSX/|\.DS_Store$|\._[^/]*$|Thumbs\.db$|desktop\.ini$)')
SYSTEM_FILES = {'app.json', 'app.elf', 'mcp.json', 'icon.bin', 'state.json', 'mcp-tools.json', 'main.lua'}


class Report:
    def __init__(self):
        self.issues = []

    def add(self, level, code, message, file=None):
        item = {'level': level, 'code': code, 'message': message}
        if file:
            item['file'] = file
        self.issues.append(item)

    def errors(self):
        return [i for i in self.issues if i['level'] == 'error']


# --- Light apps: main.lua (a port of bobo-cloud src/lib/app-check/lua.ts, same codes) ---------------------
# Size and encoding, bytecode, lexical syntax errors (unfinished strings / long strings / long comments,
# non-ASCII outside strings and comments) and the sandbox, statically: the firmware (lib/BoboLua/src/LuaApi.cpp)
# opens only base / string / table / math / utf8 without dofile, loadfile, load, require, warn and string.dump;
# collectgarbage takes only count / collect / step; there is no io, os, debug, package or coroutine. Lexical
# only: a name declared anywhere with local / as a parameter / as a for variable does not count; field access,
# table-constructor keys and goto labels are skipped. Full syntax errors still need luasim or the device.

LUA_SOURCE_BYTES = 64 * 1024
# app.json permissions -> the bobo.* namespaces they unlock (API7.md §5.6; cloud host.ts LUA_PERMISSIONS).
LUA_PERMISSIONS = {'reader.open': ('reader',), 'playback': ('playback',), 'buttons': ('buttons',),
                   'alarm': ('alarm',), 'haptic': ('haptic',),
                   # API 8 (API8.md): the reading engine's book, reading time, home-page books.
                   'reader.engine': ('book',), 'reading.stats': ('reading',), 'home.books': ('home',)}
# The firmware also takes these names (LuaVm.cpp permissionBit: "reader" = "reader.open").
LUA_PERMISSION_ALIASES = {'reader': 'reader.open'}
# API 8 (src/apps/AppPermissions.cpp): an entry shaped like a name (lowercase letter, then [a-z0-9._-],
# <= 32 bytes) must be a key of LUA_PERMISSIONS or LUA_PERMISSION_ALIASES when "api" >= 8, any runtime;
# anything else is free text shown to people.
PERMISSION_NAME_RE = re.compile(r'[a-z][a-z0-9._-]{0,31}')  # use fullmatch: "$" would accept a trailing \n
# The API that introduced each light-app permission (cloud host.ts LUA_PERMISSIONS[...].since).
LUA_PERMISSION_SINCE = {'reader.open': 7, 'playback': 7, 'buttons': 7, 'alarm': 7, 'haptic': 7,
                        'reader.engine': 8, 'reading.stats': 8, 'home.books': 8}
# From API 8 (app.schema.json): at most 8 entries, each at most 80 characters.
PERMISSIONS_MAX, PERMISSION_CHARS = 8, 80
# API 8 (API8.md §2.3): the logical keys a Lua app claims or binds to. ELF apps may claim more board keys.
LUA_USER_KEYS = ('up', 'down', 'confirm')
# API 8 "reader" block (src/apps/ReaderEngines.cpp).
READER_FORMATS = {'epub', 'txt', 'md', 'cbz', 'cbr', 'zip', 'pdf', 'mobi', 'azw3', 'fb2'}
_ABSENT = object()  # a missing JSON key (cloud: undefined), unlike an explicit null


def classify_permissions(value, api, light):
    """app.json "permissions" the way the store reads it (cloud manifest.ts classifyPermissions).

    From API 8 an entry shaped like a permission name must be a known name; anything else is disclosure text
    shown to people, never trimmed into a grant; at most 8 entries of at most 80 characters, no NUL. Before
    API 8 a light app lists only names (trimmed, strings or {"name": ...}) its API already has; a native app's
    entries are all text. Returns {permissions (normalised), text, unknown, duplicate, invalid}."""
    present = value is not _ABSENT
    value = value if present else None
    perms, text, unknown, duplicate = [], [], [], []
    entries = value if isinstance(value, list) else []
    modern = api >= 8
    if modern:
        invalid = (present and not isinstance(value, list)) or len(entries) > PERMISSIONS_MAX
    else:
        invalid = light and value is not None and not isinstance(value, list)
    for entry in entries:
        raw = entry if isinstance(entry, str) else entry.get('name') if isinstance(entry, dict) else None
        if not isinstance(raw, str) or (modern and (len(raw) > PERMISSION_CHARS or '\0' in raw)):
            if modern or light:
                invalid = True
            continue
        name = raw if modern else raw.strip()
        if (not modern and not light) or (modern and not PERMISSION_NAME_RE.fullmatch(name)):
            if raw.strip():
                text.append(raw)
            continue
        perm = name if name in LUA_PERMISSIONS else LUA_PERMISSION_ALIASES.get(name)
        if not perm or (not modern and LUA_PERMISSION_SINCE[perm] > api):
            unknown.append(name)
        elif perm in perms:
            duplicate.append(name)
        else:
            perms.append(perm)
    return {'permissions': perms, 'text': text, 'unknown': unknown, 'duplicate': duplicate, 'invalid': invalid}


def api8_manifest_issues(manifest, api):
    """app.json permission and "reader" rules (cloud manifest.ts inspectManifestCapabilities, firmware
    apps::manifest::check): [(code, message)]. A light app's API 7 permission errors are added by inspect()."""
    issues = []
    runtime = manifest.get('runtime')
    light = isinstance(runtime, str) and runtime.strip() == 'lua'
    parsed = classify_permissions(manifest.get('permissions', _ABSENT), LIGHT_API if light and api < LIGHT_API else api,
                                  light)
    if api >= 8:
        if parsed['invalid']:
            issues.append(('permission_unknown', 'permissions 要是最多 8 项的数组，每项是最多 80 个字的字符串'
                           '（或带字符串 name 的对象），不能含 NUL'))
        for name in parsed['unknown']:
            issues.append(('permission_unknown', f'permissions 里的「{name}」不是已知的权限名（api ≥ 8 时设备会拒绝安装）'))
    if 'reader' not in manifest:
        return issues
    reader = manifest['reader']
    if not isinstance(reader, dict):
        issues.append(('reader_invalid', '"reader" 要是对象：{"formats": [...], "name": "...", "description": "..."}'))
    else:
        formats = reader.get('formats')
        def too_long(key, limit):
            return key in reader and (not isinstance(reader[key], str) or len(reader[key]) > limit)
        if not isinstance(formats, list) or not 1 <= len(formats) <= 8:
            issues.append(('reader_invalid', 'reader.formats 要有 1–8 种格式'))
        elif not all(isinstance(f, str) and f in READER_FORMATS for f in formats) or len(set(formats)) != len(formats):
            issues.append(('reader_invalid', 'reader.formats 只能取 ' + ' '.join(sorted(READER_FORMATS)) + '，且不能重复'))
        elif too_long('name', 24) or too_long('description', 80):
            issues.append(('reader_invalid', 'reader.name 最多 24 个字，reader.description 最多 80 个字（均为可选字符串）'))
        if api < 8:
            issues.append(('reader_invalid', '"reader"（阅读引擎）需要 "api": 8'))
        if 'reader.engine' not in parsed['permissions']:
            issues.append(('reader_invalid', '声明了 "reader" 就要在 permissions 里写 "reader.engine"'))
    return issues

KEYWORDS = {'and', 'break', 'do', 'else', 'elseif', 'end', 'false', 'for', 'function', 'goto', 'if', 'in', 'local',
            'nil', 'not', 'or', 'repeat', 'return', 'then', 'true', 'until', 'while', 'global'}
OPS3 = ('...',)
OPS2 = ('==', '~=', '<=', '>=', '//', '::', '<<', '>>', '..')
OPS1 = set('+-*/%^#&~|<>=(){}[];:,.')
_LOAD = '不能在运行时装载代码（load / loadfile / dofile / require 都被去掉了）'
FORBIDDEN_GLOBALS = {
    'load': _LOAD, 'loadfile': _LOAD, 'dofile': _LOAD,
    'require': '没有模块系统：多文件开发用 app-sdk/tools/luabundle.py 拼成一个 main.lua',
    'loadstring': '不能在运行时装载代码（Lua 5.1 的 loadstring 在 5.5 里也不存在）',
    'warn': 'warn 被去掉了，用 print 或 bobo.log 写日志',
    'io': '没有文件接口：存档用 bobo.state',
    'os': '没有 os 库：时间用 bobo.time，退出用 bobo.exit()',
    'debug': '没有 debug 库',
    'package': '没有 package 库（也没有 require）',
    'coroutine': '没有协程：长计算用 bobo.timer.after(0) 分片',
}
GC_OPTIONS = {'count', 'collect', 'step'}
_DIGIT = re.compile(r'[0-9]')
_NUMCH = re.compile(r'[0-9A-Za-z_.]')
_NAME0 = re.compile(r'[A-Za-z_]')
_NAMECH = re.compile(r'[A-Za-z0-9_]')


class LexError(Exception):
    def __init__(self, line, message):
        super().__init__(message)
        self.line = line


class EscapedStr(tuple):
    """A quoted-string token whose source used backslash escapes (cloud lua.ts Tok.escaped)."""


def lua_tokens(src):
    """Lua 5.5 tokens as (kind, value, line); kind in name / kw / str / num / op. Raises LexError."""
    out = []
    n = len(src)
    i, line = 0, 1
    if src.startswith('#'):  # a first-line #! is skipped by Lua
        while i < n and src[i] != '\n':
            i += 1

    def long_level(at):
        if at >= n or src[at] != '[':
            return -1
        j = at + 1
        while j < n and src[j] == '=':
            j += 1
        return j - at - 1 if j < n and src[j] == '[' else -1

    def skip_long(at, level, what):
        nonlocal line
        close = ']' + '=' * level + ']'
        end = src.find(close, at + level + 2)
        if end < 0:
            raise LexError(line, f'未结束的{what}（从第 {line} 行开始的 [{"=" * level}[ 没有对应的 {close}）')
        body = src[at + level + 2:end]
        line += body.count('\n')
        return end + len(close), body

    while i < n:
        c = src[i]
        if c == '\n':
            line += 1
            i += 1
            continue
        if c in ' \t\r\f\v':
            i += 1
            continue
        if c == '-' and src[i + 1:i + 2] == '-':
            level = long_level(i + 2)
            if level >= 0:
                i, _ = skip_long(i + 2, level, '长注释')
                continue
            while i < n and src[i] != '\n':
                i += 1
            continue
        if c == '[':
            level = long_level(i)
            if level >= 0:
                start = line
                i, body = skip_long(i, level, '长字符串')
                out.append(('str', re.sub(r'^(?:\r\n|\n\r|\r|\n)', '', body), start))  # Lua skips the first newline
                continue
        if c in '"\'':
            start = line
            j, value = i + 1, []
            while True:
                if j >= n or src[j] == '\n':
                    raise LexError(start, f'未结束的字符串（第 {start} 行）')
                ch = src[j]
                if ch == c:
                    break
                if ch == '\\':
                    nxt = src[j + 1] if j + 1 < n else ''
                    if nxt == '\n':
                        line += 1
                    if nxt == 'z':  # \z skips the following white space, newlines included
                        j += 2
                        while j < n and src[j].isspace():
                            if src[j] == '\n':
                                line += 1
                            j += 1
                        continue
                    value.append('\n' if nxt == 'n' else nxt)
                    j += 2
                    continue
                value.append(ch)
                j += 1
            tok = ('str', ''.join(value), start)
            # Not every Lua escape is decoded here (e.g. \x75): don't infer exact key names from such strings.
            out.append(EscapedStr(tok) if '\\' in src[i + 1:j] else tok)
            i = j + 1
            continue
        if _DIGIT.match(c) or (c == '.' and _DIGIT.match(src[i + 1:i + 2] or 'x')):
            j = i
            while j < n and (_NUMCH.match(src[j]) or (src[j] in '+-' and src[j - 1] in 'eEpP')):
                j += 1
            out.append(('num', src[i:j], line))
            i = j
            continue
        if _NAME0.match(c):
            j = i + 1
            while j < n and _NAMECH.match(src[j]):
                j += 1
            word = src[i:j]
            out.append(('kw' if word in KEYWORDS else 'name', word, line))
            i = j
            continue
        if src[i:i + 3] in OPS3:
            out.append(('op', src[i:i + 3], line))
            i += 3
            continue
        if src[i:i + 2] in OPS2:
            out.append(('op', src[i:i + 2], line))
            i += 2
            continue
        if c in OPS1:
            out.append(('op', c, line))
            i += 1
            continue
        if c == '﻿' and i == 0:
            i += 1
            continue
        raise LexError(line, f'第 {line} 行有 Lua 不认识的字符「{c}」（中文等非 ASCII 字符只能写在字符串或注释里）')
    return out


def lua_local_names(toks):
    """Names declared with local / as parameters / as for variables, anywhere in the file."""
    names = set()

    def name_list(start):
        # a, b <const>, c / a parameter list: names separated by commas (cloud lua.ts localNames)
        k, n = start, len(toks)
        while k < n and toks[k][0] == 'name':
            names.add(toks[k][1])
            k += 1
            if k + 2 < n and toks[k][:2] == ('op', '<') and toks[k + 1][0] == 'name' and toks[k + 2][:2] == ('op', '>'):
                k += 3
            if k >= n or toks[k][:2] != ('op', ','):
                break
            k += 1

    for k, (kind, value, _) in enumerate(toks):
        if kind != 'kw':
            continue
        if value in ('local', 'for'):
            name_list(k + 1)
        if value == 'local' and k + 2 < len(toks) and toks[k + 1][1] == 'function' and toks[k + 2][0] == 'name':
            names.add(toks[k + 2][1])
        if value == 'function':
            k2 = k + 1
            while k2 < len(toks) and not (toks[k2][0] == 'op' and toks[k2][1] == '('):
                k2 += 1
            name_list(k2 + 1)
    return names


def lua_permissions(value, api=LIGHT_API):
    """A light app's permissions -> (normalised list, unknown names, invalid, duplicates); classify_permissions.
    From API 8 disclosure text such as "网络：……" is neither a grant nor unknown."""
    parsed = classify_permissions(_ABSENT if value is None else value, max(api, LIGHT_API), True)
    return parsed['permissions'], parsed['unknown'], parsed['invalid'], parsed['duplicate']


def _literal_claim_keys(toks, at):
    """The literal strings in claim{keys = {...}, ...} / claim({...}) (cloud lua.ts literalClaimKeys), else [].
    Only simple named options and list constructors: calls, expressions, computed fields, a repeated keys
    field or keys from a variable are not guessed at."""
    n = len(toks)

    def op(v):
        return at < n and toks[at][0] == 'op' and toks[at][1] == v

    def take(v):
        nonlocal at
        if not op(v):
            return False
        at += 1
        return True

    def separator():
        return take(',') or take(';')

    parenthesized = take('(')
    if not take('{'):
        return []
    keys, seen_keys = [], False
    while not op('}'):
        if at < n and toks[at][0] == 'name':
            field = toks[at][1]
            at += 1
        elif take('[') and at < n and toks[at][0] == 'str' and not isinstance(toks[at], EscapedStr):
            field = toks[at][1]
            at += 1
            if not take(']'):
                return []
        else:
            return []
        if not take('=') or (field == 'keys' and seen_keys):
            return []
        seen_keys = seen_keys or field == 'keys'
        if take('{'):
            while not op('}'):
                item = toks[at] if at < n else None
                at += 1
                if not item or not (item[0] in ('str', 'name', 'num') or (item[0] == 'kw' and item[1] in ('true', 'false'))):
                    return []
                if field == 'keys' and item[0] != 'name' and not isinstance(item, EscapedStr):
                    keys.append(item)
                if not separator():
                    break
            if not take('}'):
                return []
        elif at < n and toks[at][0] in ('name', 'str'):
            at += 1
        else:
            return []
        if not separator():
            break
    if not take('}') or (parenthesized and not op(')') and not op(',')):
        return []
    return keys


def _literal_binding_keys(toks, at, unbind):
    """Invalid literal key names in bind(source, gesture, action) / unbind(source, gesture) (cloud lua.ts
    literalBindingKeys): the source must be up or down, an API 8 action up, down, confirm or "none"."""
    n = len(toks)
    if at >= n or toks[at][0] != 'op' or toks[at][1] != '(':
        return []
    at += 1
    bad, i = [], 0
    while True:
        arg = toks[at] if at < n else None
        at += 1
        if not arg or not (arg[0] in ('str', 'name') or (arg[0] == 'kw' and arg[1] == 'nil')):
            return []
        if arg[0] == 'str' and not isinstance(arg, EscapedStr) and (
                (i == 0 and arg[1] not in ('up', 'down')) or
                (not unbind and i == 2 and arg[1] != 'none' and arg[1] not in LUA_USER_KEYS)):
            bad.append(arg)
        sep = toks[at] if at < n else None
        at += 1
        if not sep or sep[0] != 'op':
            return []
        if sep[1] == ')':
            return bad
        if sep[1] != ',':
            return []
        i += 1


def check_lua_source(data, declared, file='main.lua', api=None):
    """(issues, summary) for main.lua's bytes and the declared (normalised) permissions. With the app's
    declared api: API 8 interfaces under an older api (lua_api) and, from API 8, literal key names outside
    the three logical keys up / down / confirm (lua_claim_key, lua_bind_key)."""
    issues = []
    summary = {'size': len(data), 'lines': 0, 'permissions': list(declared), 'uses': [], 'ok': False}

    def add(level, code, message):
        issues.append({'level': level, 'code': code, 'message': message, 'file': file})

    def done():
        summary['ok'] = not any(i['level'] == 'error' for i in issues)
        return issues, summary

    if not 0 < len(data) <= LUA_SOURCE_BYTES:
        add('error', 'lua_invalid', f'{file} 有 {len(data)} 字节；轻应用的源码是 1–{LUA_SOURCE_BYTES} 字节'
            '（多文件用 luabundle.py 拼接后也不能超过 64 KB）')
        return done()
    if data[:4] == b'\x1bLua':
        add('error', 'lua_invalid', f'{file} 是预编译的 Lua 字节码；设备只运行源码（"t" 模式装载），请上传 .lua 源文件')
        return done()
    if b'\0' in data:
        add('error', 'lua_invalid', f'{file} 里有 NUL 字节，不是 Lua 源码文本')
        return done()
    try:
        text = data.decode('utf-8')
    except UnicodeDecodeError:
        add('warning', 'lua_encoding', f'{file} 不是合法的 UTF-8；字符串里的中文在设备上会显示成乱码')
        text = data.decode('utf-8', 'replace')
    if text.startswith('﻿'):
        text = text[1:]
    summary['lines'] = len(text.split('\n'))
    try:
        toks = lua_tokens(text)
    except LexError as e:
        add('error', 'lua_syntax', f'{file}：{e}')
        return done()

    local = lua_local_names(toks)
    forbidden = {}
    uses = set()
    needs_permission = set()
    needs_api8 = {}  # insertion-ordered set
    namespaces = {ns: perm for perm, spaces in LUA_PERMISSIONS.items() for ns in spaces}
    has_start = has_return = False
    for k, (kind, value, line) in enumerate(toks):
        prev = toks[k - 1] if k > 0 else None
        nxt = toks[k + 1] if k + 1 < len(toks) else None
        if kind == 'kw' and value == 'return':
            has_return = True
        if kind != 'name':
            continue
        if value == 'start':
            has_start = True
        field = prev is not None and prev[0] == 'op' and prev[1] in ('.', ':')
        before = toks[k - 2] if k >= 2 else None
        # bobo.<service> (not x.bobo.<service>, nor a local named bobo): permissions and API level.
        if field and prev[1] == '.' and before and before[0] == 'name' and before[1] == 'bobo' and value in namespaces \
                and 'bobo' not in local and not (k >= 3 and toks[k - 3][0] == 'op' and toks[k - 3][1] in ('.', ':')):
            perm = namespaces[value]
            uses.add(value)
            if LUA_PERMISSION_SINCE[perm] >= 8:
                needs_api8[f'bobo.{value}'] = True
            after = toks[k + 2] if k + 2 < len(toks) else None
            method = after[1] if value == 'buttons' and nxt and nxt[:2] == ('op', '.') and after and after[0] == 'name' \
                else ''
            # LuaApi.cpp: b_available reads the board policy, b_release succeeds without the permission.
            if method not in ('available', 'release'):
                needs_permission.add(value)
            if method in ('claim', 'release', 'available'):
                needs_api8[f'bobo.buttons.{method}'] = True
            if method in ('bind', 'unbind') and api is not None and api >= 8:
                bad = _literal_binding_keys(toks, k + 3, method == 'unbind')
                if bad:
                    shown = '、'.join(json.dumps(t[1], ensure_ascii=False) for t in bad)
                    add('error', 'lua_bind_key', f'{file} 第 {bad[0][2]} 行 bobo.buttons.{method} 的键名 {shown} 无效；'
                        '来源只支持 up、down，API 8 映射目标只支持 up、down、confirm（nil 或 "none" 解绑）')
            if method == 'claim' and api is not None and api >= 8:
                bad = [t for t in _literal_claim_keys(toks, k + 3) if t[1] not in LUA_USER_KEYS]
                if bad:
                    shown = '、'.join(dict.fromkeys(json.dumps(t[1], ensure_ascii=False) for t in bad))
                    add('error', 'lua_claim_key', f'{file} 第 {bad[0][2]} 行申请了 {shown}；API 8 轻应用只应借用 up、down、confirm')
        if field and prev[1] == '.' and value == 'dump' and before and before[1] == 'string' and \
                not (k >= 3 and toks[k - 3][1] == '.'):
            forbidden.setdefault('string.dump', []).append(line)
        if field:
            continue
        if prev is not None and ((prev[0] == 'kw' and prev[1] == 'goto') or (prev[0] == 'op' and prev[1] == '::')):
            continue
        # A table-constructor key: { load = 1 } / { io = x, ... }
        if nxt and nxt[0] == 'op' and nxt[1] == '=' and prev and prev[0] == 'op' and prev[1] in ('{', ',', ';'):
            continue
        if value in FORBIDDEN_GLOBALS and value not in local:
            forbidden.setdefault(value, []).append(line)
        if value == 'collectgarbage' and value not in local and nxt:
            arg = toks[k + 2] if k + 2 < len(toks) else None
            if nxt[0] == 'op' and nxt[1] == '(' and arg and arg[0] == 'str' and arg[1] not in GC_OPTIONS:
                forbidden.setdefault(f'collectgarbage("{arg[1]}")', []).append(line)
            if nxt[0] == 'str' and nxt[1] not in GC_OPTIONS:
                forbidden.setdefault(f'collectgarbage "{nxt[1]}"', []).append(line)

    for name, lines in forbidden.items():
        seen = list(dict.fromkeys(lines))
        where = f"第 {'、'.join(map(str, seen[:5]))} 行{' 等' if len(lines) > 5 else ''}"
        why = ('string.dump 被去掉了（设备不收字节码）' if name == 'string.dump'
               else 'collectgarbage 只接受 "count"、"collect"、"step"' if name.startswith('collectgarbage')
               else FORBIDDEN_GLOBALS[name])
        add('error', 'lua_forbidden', f'{file} {where}用到了 {name}：{why}。轻应用的沙盒里没有它，运行到这里会报错并结束应用')
    if api is not None and api < 8 and needs_api8:
        add('error', 'lua_api', f"{file} 用到了 {'、'.join(needs_api8)}；这些接口需要在 app.json 声明 \"api\": 8")
    summary['uses'] = sorted(uses)
    for ns in summary['uses']:
        perm = namespaces[ns]
        if ns in needs_permission and perm not in declared:
            add('warning', 'lua_permission_undeclared',
                f'{file} 用到了 bobo.{ns}，但 app.json 的 permissions 没有 "{perm}"：调用会返回 nil, "denied"')
    if not has_start or not has_return:
        add('warning', 'lua_no_start', f'{file} 里没有找到 return 与 start：main.lua 要返回一张带 start 函数的表（API7.md §3）')
    return done()


def read_zip(data):
    """{path: bytes} without folders and OS junk, the common root folder stripped. Raises ValueError."""
    try:
        z = zipfile.ZipFile(io.BytesIO(data))
    except zipfile.BadZipFile as e:
        raise ValueError(f'无法读取 zip：{e}')
    files, total = {}, 0
    for info in z.infolist():
        name = info.filename.replace('\\', '/')
        if name.endswith('/') or IGNORED.search(name):
            continue
        if len(files) >= LIMITS['zip_entries']:
            raise ValueError(f"文件数量超过 {LIMITS['zip_entries']}")
        total += info.file_size
        if total > LIMITS['unzipped']:
            raise ValueError('解压后超过 8 MB')
        if info.flag_bits & 0x1:
            raise ValueError('zip 加密了')
        files[name] = z.read(info)
    if files:
        first = next(iter(files)).split('/')[0]
        if all(p.startswith(first + '/') for p in files):
            files = {p[len(first) + 1:]: d for p, d in files.items()}
    return files


def parse_json(data):
    try:
        value = json.loads(data.decode('utf-8-sig'))
    except (UnicodeDecodeError, ValueError):
        return None
    return value if isinstance(value, dict) else None


def ui_file_name(manifest):
    ui = manifest.get('ui') if isinstance(manifest.get('ui'), str) else ''
    ui = ui.strip()
    return ui if ui and SEGMENT.match(ui) and '..' not in ui and len(ui) <= 64 else None


def data_file_path(source, manifest):
    """files/<rel> -> (<rel>, None) or (None, 'path'|'reserved') (layout.ts dataFilePath)."""
    rel = source[len('files/'):]
    parts = rel.split('/')
    if not rel or len(parts) > 2 or len(rel) > 64 or not all(SEGMENT.match(p) for p in parts) or '..' in rel:
        return None, 'path'
    low = rel.lower()
    ui = (ui_file_name(manifest) or '').lower()
    if low in SYSTEM_FILES or (ui and low == ui) or parts[0].lower() == 'user' or low.startswith('.new-'):
        return None, 'reserved'
    return rel, None


def board_delivery(manifest, paths, board):
    """[(source, installed path)], missing reason (layout.ts boardDelivery)."""
    target = BOARDS[board]
    out, taken = [], set()

    def add(source, path):
        if source not in paths or path in taken:
            return False
        out.append((source, path))
        taken.add(path)
        return True

    add('app.json', 'app.json')
    add('mcp.json', 'mcp.json')
    if manifest.get('runtime') == 'lua':  # a light app (API7.md): the same main.lua on every board, no ui / ELF
        add(f"icon-{target['icon']}.bin", 'icon.bin')
        lua = add('main.lua', 'main.lua')
        for source in sorted(p for p in paths if p.startswith('files/')):
            path, _ = data_file_path(source, manifest)
            if path:
                add(source, path)
        return out, None if lua else '缺 main.lua'
    ui = ui_file_name(manifest)
    add(ui, ui) if ui else add('ui.json', 'ui.json')
    add(f"icon-{target['icon']}.bin", 'icon.bin')
    for source in sorted(p for p in paths if p.startswith('files/')):
        path, _ = data_file_path(source, manifest)
        if path:
            add(source, path)
    if isinstance(manifest.get('elf'), str) and manifest.get('elf') and \
            not add(f"elf/{target['arch']}/app.elf", 'app.elf'):
        return out, f"缺 {target['arch']} ELF"
    return out, None


def icon_problem(data, size):
    if len(data) < 12 or data[:8] != b'BOBOICN1':
        return '不是 BOBOICN1 位图（用打包工具从 icon.png 生成）'
    w, h = data[8] | data[9] << 8, data[10] | data[11] << 8
    if w != size or h != size:
        return f'尺寸是 {w}×{h}，应为 {size}×{size}'
    if len(data) != 12 + h * ((w + 7) // 8):
        return f'长度 {len(data)} 字节与 {w}×{h} 不符'
    if len(data) > LIMITS['icon']:
        return '超过 1 KB'
    if size not in (40, 56):
        return '只有 icon-40.bin（3.97 寸）和 icon-56.bin（4.7 寸）会被使用'
    return ''


def check_reserved_elf(r, data, target, path):
    """elf/<reserved arch>/app.elf (cloud elf.ts checkReservedElf): the header only; never delivered."""
    arch = RESERVED_ARCHS[target]
    if len(data) > LIMITS['elf']:
        r.add('error', 'elf_too_large', f'{path} 有 {-(-len(data) // 1024)} KB，设备只加载不超过 512 KB 的 ELF', path)
    if len(data) < 52 or data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
        r.add('error', 'elf_not_elf', f'{path} 不是 32 位小端 ELF', path)
        return
    etype, machine = struct.unpack_from('<HH', data, 16)
    if machine != arch['machine']:
        r.add('error', 'elf_machine', f"{path} 是 machine {machine} 的程序，但 elf/{target}/ 要放 {arch['isa']} 的构建", path)
    elif etype != 3:  # ET_DYN
        r.add('error', 'elf_type', f'{path} 的类型是 {etype}，应是共享对象（ET_DYN，-fPIC -shared）', path)
    r.add('warning', 'elf_arch_reserved', f"{path}：{arch['isa']}（{target}）还没有主板与加载器，只检查了文件头；"
          '这份 ELF 会保存，但不会下发给任何设备', path)


def elf_code(message):
    """elfcheck's messages -> the store's issue codes."""
    rules = [('not an ELF', 'elf_not_elf'), ('ELF class', 'elf_not_elf'), ('e_machine', 'elf_machine'),
             ('built for', 'elf_machine'), ('float ABI', 'elf_float_abi'), ('e_type', 'elf_type'),
             ('bytes: app.elf may be at most', 'elf_too_large'), ('no .text', 'elf_no_text'),
             ('relocation', 'elf_reloc'), ('does not export', 'elf_unknown_symbol'), ('outside the file', 'elf_corrupt')]
    for needle, code in rules:
        if needle in message:
            return code
    return 'elf_corrupt'


def inspect(files, package_size, host=None):
    """The report for a package's files ({path: bytes}, root folder already stripped)."""
    r = Report()
    host_api, host_syms = host or elfcheck.load_host_symbols()
    result = {'ok': False, 'host_api': host_api, 'package_size': package_size, 'app': None, 'boards': [],
              'issues': r.issues}
    bad = [p for p in files if not SAFE_PATH.match(p) or '..' in p]
    if bad:
        r.add('error', 'bad_path', f"不支持的文件路径：{'、'.join(bad[:5])}（仅限字母数字 . _ -，最多 4 层）")
    if package_size > LIMITS['package']:
        r.add('error', 'package_too_large', f'应用包有 {package_size / 1048576:.2f} MB，上限 2 MB')
    app_data = files.get('app.json')
    if app_data is None:
        r.add('error', 'missing_app_json', '包里没有 app.json（原生应用的清单，放在 zip 根目录）')
        return finish(r, result)
    manifest = parse_json(app_data) if len(app_data) <= LIMITS['manifest'] else None
    if manifest is None:
        r.add('error', 'app_json_invalid', 'app.json 不是合法的 JSON 对象，或超过 8 KB', 'app.json')
        return finish(r, result)

    app_id = str(manifest.get('id') or '').strip()
    version = str(manifest.get('version') or '').strip()
    api = manifest.get('api', 1)
    if not APP_ID.match(app_id):
        r.add('error', 'bad_id', f'app.json 的 id「{app_id}」只能包含小写字母、数字和连字符（3–40 位）', 'app.json')
    elif app_id in RESERVED:
        r.add('error', 'reserved_id', f'应用 ID「{app_id}」是保留名称（系统内置应用或网站路由）', 'app.json')
    if not SEMVER.match(version):
        r.add('error', 'bad_version', 'app.json 的 version 必须是 "X.Y.Z" 字符串', 'app.json')
    api_ok = isinstance(api, int) and not isinstance(api, bool) and api >= 1
    if not api_ok:
        r.add('error', 'bad_api', 'app.json 的 api 必须是正整数', 'app.json')
    elif api > host_api:
        r.add('error', 'api_too_new', f'app.json 声明 api {api}，这份 SDK 的固件最高支持 API {host_api}', 'app.json')
    name = manifest['name'].strip() if isinstance(manifest.get('name'), str) else ''
    declared_api = api if api_ok else 1
    cloud_only = manifest.get('cloud_only') is True
    wants_elf = isinstance(manifest.get('elf'), str) and bool(manifest.get('elf'))
    for code, message in api8_manifest_issues(manifest, declared_api):
        r.add('error', code, message, 'app.json')

    raw_ui = manifest.get('ui') if isinstance(manifest.get('ui'), str) else ''
    ui = ui_file_name(manifest)
    if raw_ui.strip() and not ui:
        r.add('error', 'ui_bad_name', f'app.json 的 "ui" 必须是包根目录里的文件名，不能是「{raw_ui}」', 'app.json')
    if ui:
        data = files.get(ui)
        if data is None:
            r.add('error', 'ui_missing', f'app.json 写了 "ui": "{ui}"，但包里没有这个文件', ui)
        else:
            parsed = parse_json(data) if len(data) <= LIMITS['ui'] else None
            if parsed is None or parsed.get('schema', 1) != 1:
                r.add('error', 'ui_invalid', f'{ui} 不是合法的 JSON 对象、超过 64 KB 或 schema 不是 1', ui)
    elif not raw_ui.strip() and 'ui.json' in files:
        r.add('warning', 'ui_undeclared', '包里有 ui.json，但 app.json 没写 "ui": "ui.json"，设备不会使用它', 'ui.json')
    mcp = files.get('mcp.json')
    if mcp is not None:
        if (parse_json(mcp) if len(mcp) <= LIMITS['mcp'] else None) is None:
            r.add('error', 'mcp_invalid', 'mcp.json 不是合法的 JSON 对象或超过 32 KB', 'mcp.json')
        if not str(manifest.get('mcp') or '').strip():
            r.add('warning', 'mcp_undeclared', '包里有 mcp.json，但 app.json 没写 "mcp": "mcp.json"，AI 工具不会启用', 'mcp.json')
    elif str(manifest.get('mcp') or '').strip():
        r.add('error', 'mcp_missing', 'app.json 写了 "mcp"，但包里没有 mcp.json', 'app.json')
    if cloud_only:
        r.add('info', 'cloud_only', '这个应用只在 BoBo 云端运行（cloud_only），设备商店不列出它', 'app.json')

    # runtime and type: light app ("runtime": "lua") / app (ELF, ui.json). API7.md §0-§1, cloud package.ts.
    runtime_value = manifest.get('runtime')
    runtime = runtime_value.strip() if isinstance(runtime_value, str) else '' if runtime_value is None else None
    if runtime is None or (runtime and runtime not in ('lua', 'elf', 'ui')):
        r.add('error', 'runtime_unknown', f'app.json 的 runtime「{runtime_value}」不受支持（lua / elf / ui，或不写）；设备会拒绝安装',
              'app.json')
    light = runtime == 'lua'
    if 'type' in manifest and manifest['type'] != ('light' if light else 'app'):
        shown = json.dumps(manifest['type'], ensure_ascii=False)
        r.add('error', 'lua_type', f'轻应用的 type 要写 "light"（或不写），不能是 {shown}' if light else
              f'app.json 写了 "type": {shown}，但没有 "runtime": "lua"；轻应用两者都要写，原生应用不写 type', 'app.json')
    if light:
        if not name:
            r.add('error', 'lua_name_missing', '轻应用要写 name（简体中文名称，启动器与商店显示它）', 'app.json')
        bad_names = [k for k in ('name', 'name_zh_hant', 'name_en') if k in manifest and (
            not isinstance(manifest[k], str) or len(manifest[k].strip()) > LIMITS['name_chars'])]
        if bad_names:
            r.add('error', 'lua_names', f"{'、'.join(bad_names)} 要是不超过 {LIMITS['name_chars']} 个字的字符串", 'app.json')
        if api_ok and declared_api < LIGHT_API:
            r.add('error', 'lua_api', f'轻应用要写 "api": {LIGHT_API}（现在是 {declared_api}）；更早的固件没有 Lua 运行时', 'app.json')
        if 'entry' in manifest and manifest['entry'] != 'main.lua':
            r.add('error', 'lua_entry', '轻应用的入口固定是 main.lua，app.json 写的是 '
                  + json.dumps(manifest['entry'], ensure_ascii=False), 'app.json')
        if wants_elf or raw_ui.strip() or any(p.startswith('elf/') for p in files):
            r.add('error', 'lua_mixed', '轻应用只有 main.lua：去掉 app.json 的 "elf" / "ui"，包里也不要放 elf/', 'app.json')
        # From API 8 the permission rules are the same for both runtimes (api8_manifest_issues: permission_unknown).
        light_perms = classify_permissions(manifest.get('permissions', _ABSENT), max(declared_api, LIGHT_API), True)
        perms = light_perms['permissions']
        if declared_api < 8 and (light_perms['invalid'] or light_perms['unknown']):
            r.add('error', 'lua_permission_unknown',
                  'permissions 应是权限名数组（字符串或带 name 的对象）' if light_perms['invalid'] else
                  f"permissions 里的 {'、'.join(f'「{p}」' for p in light_perms['unknown'])} 不是 API 7 轻应用的权限"
                  '（只能取 reader.open（别名 reader）、playback、buttons、alarm、haptic；reader.engine、reading.stats、'
                  'home.books 与「网络：……」这样的说明文字要写 "api": 8）', 'app.json')
        src = files.get('main.lua')
        if src is None:
            r.add('error', 'lua_missing', '轻应用（"runtime": "lua"）的包根目录要有 main.lua', 'app.json')
        else:
            lua_issues, result['lua'] = check_lua_source(src, perms, api=declared_api)
            r.issues.extend(lua_issues)
        extra = [p for p in files if p.lower().endswith('.lua') and p != 'main.lua']
        if extra:
            more = f' 等 {len(extra)} 个' if len(extra) > 5 else ''
            r.add('error', 'lua_multiple_sources',
                  f"设备只装 main.lua，这些不会安装：{'、'.join(extra[:5])}{more}（用 luabundle.py 拼成一个文件）")
        if any(p.startswith('files/') for p in files):
            r.add('warning', 'lua_files', '轻应用读不到 files/ 下的数据文件（沙盒没有文件接口）；它们仍会装到设备上，但用不上')
    else:
        if not name:
            r.add('warning', 'name_missing', 'app.json 没有 name，启动器会显示应用 ID', 'app.json')
        if 'main.lua' in files or (isinstance(manifest.get('lua'), str) and manifest.get('lua')):
            r.add('warning', 'lua_runtime_missing',
                  '包里有 main.lua（或 app.json 写了 "lua"），但没有 "runtime": "lua"：设备不会把它当轻应用运行', 'app.json')

    elf_files = [p for p in files if p.startswith('elf/')]
    unknown = [p for p in elf_files if not ELF_ENTRY.match(p)]
    if unknown:
        r.add('error', 'elf_unknown_target',
              f"elf/ 下只能有 elf/s3/app.elf、elf/s31/app.elf（以及占位的 elf/sf32lb57/app.elf），多出：{'、'.join(unknown)}")
    elf_ok, api_used = {}, declared_api
    for path in sorted(p for p in elf_files if ELF_ENTRY.match(p)):
        target = path.split('/')[1]
        if target in RESERVED_ARCHS:
            check_reserved_elf(r, files[path], target, path)
            continue
        rep = elfcheck.check_bytes(files[path], path, target, None, (host_api, host_syms))
        for w in rep['warnings']:
            r.add('warning', 'elf_reloc_none' if 'R_XTENSA_NONE' in w else 'elf_section', w, path)
        for e in rep['errors']:
            if 'newer than this SDK' in e:
                continue
            r.add('error', elf_code(e), e, path)
        ok = rep['ok'] or all('newer than this SDK' in e for e in rep['errors'])
        if api_ok and rep['required_api'] > declared_api:
            names = sorted(i['name'] for i in rep['imports'] if i['since'] > declared_api)
            r.add('error', 'api_mismatch', f"{path} 用到了 API {rep['required_api']} 的函数 {'、'.join(names[:8])}，"
                  f"但 app.json 只声明了 api {declared_api}；请改成 \"api\": {rep['required_api']}", path)
            ok = False
        api_used = max(api_used, rep['required_api'])
        elf_ok[target] = ok
    if wants_elf and not elf_ok and not unknown:
        r.add('error', 'elf_missing', 'app.json 声明了 elf，但包里没有 elf/s3/app.elf 或 elf/s31/app.elf')
    if not wants_elf and elf_ok:
        r.add('warning', 'elf_undeclared', '包里有 ELF，但 app.json 没写 "elf": "app.elf"，设备不会加载它', 'app.json')

    for path in [p for p in files if ICON.match(p)]:
        problem = icon_problem(files[path], int(ICON.match(path).group(1)))
        if problem:
            r.add('error', 'icon_invalid', f'{path}：{problem}', path)

    data = [p for p in files if p.startswith('files/')]
    if len(data) > LIMITS['data_files']:
        r.add('error', 'files_too_many', f"files/ 下有 {len(data)} 个文件，上限 {LIMITS['data_files']}")
    for p in data:
        _, reason = data_file_path(p, manifest)
        if reason == 'path':
            r.add('error', 'files_bad_path', f'{p}：设备路径只能有一层子目录、不超过 64 个字符，且每段以字母或数字开头', p)
        elif reason == 'reserved':
            r.add('error', 'files_reserved', f'{p} 会覆盖应用目录里的系统文件', p)

    blocking = [i for i in r.errors() if not str(i.get('file', '')).startswith('elf/') and i['code'] != 'icon_invalid']
    paths = set(files)
    for board, b in BOARDS.items():
        delivered, missing = board_delivery(manifest, paths, board)
        size = sum(len(files[s]) for s, _ in delivered)
        icon_bad = any(i['code'] == 'icon_invalid' and i.get('file') == f"icon-{b['icon']}.bin" for i in r.issues)
        reason = ''
        if cloud_only:
            reason = '只在云端运行'
        elif blocking:
            reason = f"包有错误（{blocking[0]['code']}）"
        elif missing:
            reason = missing
        elif wants_elf and b['arch'] in elf_ok and not elf_ok[b['arch']]:
            reason = f"{b['arch']} ELF 有错误"
        elif icon_bad:
            reason = f"icon-{b['icon']}.bin 格式不对"
        elif size > LIMITS['install']:
            reason = f'要下载 {size / 1048576:.2f} MB，超过 2 MB'
            r.add('error', 'install_too_large', f"{b['label']}：{reason}（设备商店会忽略这个应用）")
        result['boards'].append({'board': board, 'label': b['label'], 'arch': b['arch'], 'installable': not reason,
                                 'reason': reason, 'size': size, 'files': [s for s, _ in delivered]})
    if not cloud_only and not r.errors() and not any(v['installable'] for v in result['boards']):
        r.add('error', 'no_board', '没有任何主板能装这个包')
    iconless = [v for v in result['boards'] if v['installable'] and f"icon-{BOARDS[v['board']]['icon']}.bin" not in paths]
    if iconless:
        r.add('warning', 'icon_missing', '、'.join(f"{v['label']}（icon-{BOARDS[v['board']]['icon']}.bin）" for v in iconless)
              + ' 没有启动器图标')
    delivered = {s for v in result['boards'] for s in v['files']}
    ignored = sorted(p for p in paths if p not in delivered and not ELF_ENTRY.match(p) and not ICON.match(p)
                     and not p.startswith('files/'))
    if ignored:
        r.add('info', 'ignored_files', f"不会安装到设备：{'、'.join(ignored[:8])}")
    names = {k: manifest[k].strip() if isinstance(manifest.get(k), str) else '' for k in ('name_zh_hant', 'name_en')}
    result['app'] = {'id': app_id, 'version': version, 'name': name, 'api': declared_api,
                     'api_used': api_used, 'elf': wants_elf, 'ui': ui, 'mcp': mcp is not None, 'cloud_only': cloud_only,
                     'runtime': 'lua' if light else 'elf' if wants_elf else 'ui', 'type': 'light' if light else 'app',
                     'archs': [] if light else [ARCH_IDS[t] for t, ok in sorted(elf_ok.items()) if ok],
                     'names': {'zh_hans': name, 'zh_hant': names['name_zh_hant'], 'en': names['name_en']}}
    return finish(r, result)


def finish(r, result):
    order = {'error': 0, 'warning': 1, 'info': 2}
    r.issues.sort(key=lambda i: order[i['level']])
    result['ok'] = not r.errors()
    if not result['boards']:
        first = r.errors()[0]['code'] if r.errors() else ''
        result['boards'] = [{'board': k, 'label': b['label'], 'arch': b['arch'], 'installable': False,
                             'reason': f'包有错误（{first}）', 'size': 0, 'files': []} for k, b in BOARDS.items()]
    return result


def check_zip(path):
    data = Path(path).read_bytes()
    try:
        files = read_zip(data)
    except ValueError as e:
        r = Report()
        r.add('error', 'zip_invalid', f'{e}（请用 zip 格式打包，不要加密）')
        return finish(r, {'ok': False, 'app': None, 'boards': [], 'issues': r.issues, 'package_size': len(data)})
    return inspect(files, len(data))


def print_report(report, file=None):
    app = report.get('app') or {}
    if app:
        uses = 'light app, main.lua' if app.get('type') == 'light' else \
            f"ELF needs {app.get('api_used')}" if app.get('elf') else 'no ELF'
        print(f"{app.get('id')} {app.get('version')}  api {app.get('api')} ({uses})")
    for b in report['boards']:
        state = f"OK, {b['size'] / 1024:.0f} KB" if b['installable'] else f"NO: {b['reason']}"
        print(f"  {b['label']:12} ({b['board']}): {state}")
    for i in report['issues']:
        print(f"  {i['level'].upper():7} {i['code']}: {i['message']}")
    print('OK' if report['ok'] else 'REJECTED (the store would refuse this upload)')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('package')
    ap.add_argument('--json', action='store_true')
    ap.add_argument('--board', choices=list(BOARDS))
    args = ap.parse_args()
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')  # GBK consoles
    report = check_zip(args.package)
    ok = report['ok']
    if args.board:
        ok = ok and next(b for b in report['boards'] if b['board'] == args.board)['installable']
    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=1))
    else:
        print_report(report)
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
