#!/usr/bin/env python3
"""Light-app (Lua) API reference generated from the runtime's code: app-sdk/ai/lua-api.json + lua-api.md.

    python app-sdk/tools/gen_lua_api.py            # runtime in this checkout
    python app-sdk/tools/gen_lua_api.py --check    # exit 1 when they are stale or the docs disagree with the code

Single source: lib/BoboLua/src/*.cpp (the luaL_Reg tables wired in installApi, each binding's argument checks,
option fields, allowed string values, permission checks and failure returns), lib/BoboLua/include/BoboLua.h
(API level, limits, permissions) and LuaVm.cpp (events). ai/lua-api.notes.json adds what code cannot say:
descriptions, return descriptions, examples, "stub" status, deprecations, `since` for functions older than the
current API level. A binding without a note still appears (inferred only) and is reported as undocumented.
API 8 modules wired with setFuncs(L, "<name>", kTable) appear when the script is run again; nothing to edit.

--check also compares the function names listed in app-sdk/docs/API7.md (and API8.md when present) section 5
with the code and fails on any name that is documented but not bound, or bound but not documented.
"""
import argparse
import hashlib
import json
import re
import sys

from pathlib import Path

SDK = Path(__file__).resolve().parents[1]
ROOT = SDK.parent
SRC = ROOT / 'lib/BoboLua/src'
HEADER = ROOT / 'lib/BoboLua/include/BoboLua.h'
INTERNAL = SRC / 'LuaInternal.h'
NOTES = SDK / 'ai/lua-api.notes.json'
OUT_JSON = SDK / 'ai/lua-api.json'
OUT_MD = SDK / 'ai/lua-api.md'
DOCS = [SDK / 'docs/API7.md', SDK / 'docs/API8.md']
SCHEMA = 1

ENUMS = {
    'ink': ['black', 'white', 'light', 'dark', 'gray1', 'gray2'],
    'font': ['small', 'body', 'title', 'digits', 'digits_large'],
}


def strip_comments(code):
    out, i, n = [], 0, len(code)
    while i < n:
        c = code[i]
        if code.startswith('//', i):
            j = code.find('\n', i)
            i = n if j < 0 else j
        elif code.startswith('/*', i):
            j = code.find('*/', i + 2)
            out.append('\n' * code.count('\n', i, n if j < 0 else j))
            i = n if j < 0 else j + 2
        elif c in '"\'':
            j = i + 1
            while j < n and code[j] != c:
                j += 2 if code[j] == '\\' else 1
            out.append(code[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return ''.join(out)


def block(code, brace):
    depth, i = 1, brace + 1
    while depth and i < len(code):
        depth += (code[i] == '{') - (code[i] == '}')
        i += 1
    return code[brace:i]


def c_functions(code, file):
    """{name: {body, line, file, extra}} for functions taking lua_State* L first."""
    out = {}
    for m in re.finditer(r'\bint\s+(\w+)\s*\(\s*lua_State\s*\*\s*L\s*(,[^)]*)?\)\s*\{', code):
        out[m.group(1)] = {'body': block(code, m.end() - 1), 'line': code.count('\n', 0, m.start()) + 1,
                           'file': file, 'extra': (m.group(2) or '').strip(', ')}
    return out


def reg_tables(code):
    out = {}
    for m in re.finditer(r'luaL_Reg\s+(\w+)\s*\[\s*\]\s*=\s*\{(.*?)\};', code, re.S):
        out[m.group(1)] = re.findall(r'\{\s*"([^"]+)"\s*,\s*(\w+)\s*\}', m.group(2))
    return out


def header_facts():
    h = strip_comments(HEADER.read_text(encoding='utf-8'))
    raw = HEADER.read_text(encoding='utf-8')
    consts = {m.group(1): m.group(2) for m in re.finditer(r'constexpr\s+\w+\s+(k\w+)\s*=\s*([^;]+);', h)}
    internal = strip_comments(INTERNAL.read_text(encoding='utf-8'))
    consts.update({m.group(1): m.group(2) for m in re.finditer(r'constexpr\s+\w+\s+(k\w+)\s*=\s*([^;]+);', internal)})

    def num(expr):
        expr = expr.strip().rstrip('u')
        try:
            return int(eval(expr.replace('u', ''), {}))  # "64 * 1024"
        except Exception:
            return expr
    limits_struct = re.search(r'struct\s+Limits\s*\{(.*?)\};', h, re.S).group(1)
    limits = {m.group(1): num(m.group(2)) for m in re.finditer(r'(\w+)\s*=\s*([^;]+);', limits_struct)}
    perms = {}
    for m in re.finditer(r'(kPerm\w+)\s*=\s*1u\s*<<\s*(\d+),\s*//\s*"([^"]+)"', raw):
        perms[m.group(1)] = {'name': m.group(3), 'bit': int(m.group(2))}
    status = re.findall(r'\bk(\w+)\s*=\s*(-?\d+),', re.search(r'enum\s+Status\s*:\s*int\s*\{(.*?)\};', h, re.S).group(1))
    return {
        'api_level': num(consts['kApiLevel']),
        'limits': {
            'source_bytes': num(consts['kMaxSourceBytes']), 'value_bytes': num(consts['kMaxValueBytes']),
            'keys': num(consts['kMaxKeys']), 'store_bytes': num(consts['kMaxStoreBytes']),
            'timers': num(consts['kMaxTimers']), 'regions': num(consts['kMaxRegions']),
            'text_bytes': num(consts.get('kMaxTextBytes', '4096')), 'id_bytes': num(consts.get('kMaxIdBytes', '32')),
            'bindings': num(consts.get('kMaxBindings', '8')),
            'heap_bytes': limits.get('heapBytes'), 'instructions_per_callback': limits.get('instructions'),
            'instructions_start': limits.get('startInstructions'), 'wall_ms_per_callback': limits.get('wallMs'),
        },
        'permissions': perms,
        'status_codes': [s[0].lower() for s in status],
    }


ARG_PATTERNS = [
    # (regex, type, required, has default)
    (r'argInt\(L,\s*(\d+)\)', 'integer', True),
    (r'optInt\(L,\s*(\d+),\s*([^)]+)\)', 'integer', False),
    (r'checkText\(L,\s*(\d+)', 'string', True),
    (r'luaL_checkl?string\(L,\s*(\d+)', 'string', True),
    (r'luaL_optl?string\(L,\s*(\d+),\s*([^,)]+)', 'string', False),
    (r'luaL_checkinteger\(L,\s*(\d+)\)', 'integer', True),
    (r'luaL_optinteger\(L,\s*(\d+),\s*([^)]+)\)', 'integer', False),
    (r'luaL_checknumber\(L,\s*(\d+)\)', 'number', True),
    (r'luaL_checktype\(L,\s*(\d+),\s*LUA_TTABLE\)', 'table', True),
    (r'toInk\(L,\s*(\d+),\s*([^)]+)\)', 'ink', False),
    (r'toFont\(L,\s*(\d+),\s*([^)]+)\)', 'font', False),
    (r'lua_toboolean\(L,\s*(\d+)\)', 'boolean', False),
    (r'lua_istable\(L,\s*(\d+)\)', 'table', False),
]
FIELD_PATTERNS = [
    (r'fieldInt\(L,\s*(\d+),\s*"(\w+)",\s*()', 'integer'),
    (r'fieldBool\(L,\s*(\d+),\s*"(\w+)",\s*()', 'boolean'),
    (r'fieldStr\(L,\s*(\d+|lua_gettop\(L\)),\s*"(\w+)",\s*(\w+)', 'string'),
    (r'fieldInk\(L,\s*(\d+),\s*"(\w+)",\s*()', 'ink'),
    (r'fieldFont\(L,\s*(\d+),\s*"(\w+)",\s*()', 'font'),
    (r'\bfield\(L,\s*(\d+),\s*"(\w+)"\)', None),
]


def call_rest(body, at):
    """The text from `at` up to the ')' closing the call it sits in (the last argument)."""
    depth, i = 0, at
    while i < len(body):
        c = body[i]
        if c == '(':
            depth += 1
        elif c == ')':
            if depth == 0:
                return body[at:i].strip()
            depth -= 1
        elif c == ',' and depth == 0:
            return body[at:i].strip()
        i += 1
    return body[at:].strip()


def follow(fn, funcs, seen=None):
    """Body of fn plus the bodies of the L-taking helpers it delegates to (return helper(L, ...))."""
    seen = seen or set()
    if fn in seen or fn not in funcs:
        return ''
    seen.add(fn)
    body = funcs[fn]['body']
    extra = ''
    for m in re.finditer(r'return\s+(\w+)\(L\b', body):
        if m.group(1) != fn:
            extra += follow(m.group(1), funcs, seen)
    return body + extra


def infer(fn, funcs, perms):
    body = follow(fn, funcs)
    params = {}

    def param(idx, typ, required, default=None, name=None):
        p = params.setdefault(idx, {'index': idx, 'name': name or f'arg{idx}', 'type': typ, 'required': required})
        if p['type'] != typ and typ:
            if {p['type'], typ} == {'table', 'string'} or p['type'] == 'table' and typ in ('ink', 'font', 'boolean'):
                p['type'] = f"{p['type']}|{typ}"
            elif p['type'] in ('boolean',):
                p['type'] = typ
        p['required'] = p['required'] or required
        if default is not None and 'default' not in p:
            p['default'] = default.strip()
        if name and p['name'].startswith('arg'):
            p['name'] = name
        return p

    for rx, typ, required in ARG_PATTERNS:
        for m in re.finditer(rx, body):
            idx = int(m.group(1))
            # variable name: "type NAME = <call>" or ", NAME = <call>"
            pre = body[max(0, m.start() - 60):m.start()]
            nm = re.search(r'(\w+)\s*=\s*(?:static_cast<[\w:]+>\()?$', pre)
            default = m.group(2) if m.re.groups >= 2 else None
            param(idx, typ, required, default, nm.group(1) if nm else None)
    var_field = {}
    for rx, typ in FIELD_PATTERNS:
        for m in re.finditer(rx, body):
            idx = int(m.group(1)) if m.group(1).isdigit() else None
            if idx is None:
                continue
            p = param(idx, 'table', params.get(idx, {}).get('required', False), name='opts' if idx > 1 else None)
            if 'table' not in p['type']:
                p['type'] = f"{p['type']}|table"
            fields = p.setdefault('fields', {})
            f = fields.setdefault(m.group(2), {'type': typ or 'any'})
            if typ and f['type'] == 'any':
                f['type'] = typ
            if typ == 'string':
                var_field[m.group(3)] = (idx, m.group(2))
            elif typ and m.re.groups >= 3 and typ not in ('ink', 'font'):
                f.setdefault('default', call_rest(body, m.end()))
    # Allowed string values: strcmp(var, "x") on a field's variable or on a positional string.
    pos_var = {}
    for m in re.finditer(r'(\w+)\s*=\s*luaL_(?:check|opt)l?string\(L,\s*(\d+)', body):
        pos_var[m.group(1)] = int(m.group(2))
    for m in re.finditer(r'strcmp\((\w+),\s*"([^"]*)"\)', body):
        var, lit = m.groups()
        if var in var_field:
            idx, name = var_field[var]
            vals = params[idx]['fields'][name].setdefault('values', [])
        elif var in pos_var and pos_var[var] in params:
            vals = params[pos_var[var]].setdefault('values', [])
        else:
            continue
        if lit not in vals:
            vals.append(lit)
    for m in re.finditer(r'luaL_arg(?:check|error)\(L,\s*(?:[^,]+,\s*)?(\d+),\s*"([^"]+)"\)', body):
        idx = int(m.group(1))
        if idx in params:
            params[idx].setdefault('checks', [])
            if m.group(2) not in params[idx]['checks']:
                params[idx]['checks'].append(m.group(2))
    permission = None
    pm = re.search(r'permitted\(L,\s*(kPerm\w+)\)', body)
    if pm and pm.group(1) in perms:
        permission = perms[pm.group(1)]['name']
    fails = set(re.findall(r'failWith\(L,\s*(k\w+)\)', body))
    if re.search(r'failWith\(L,\s*st\)', body):
        fails |= {'kUnavailable', 'kBusy', 'kIo'}  # the host service's own status, passed through
    fails = sorted(fails)
    errors = sorted(set(re.findall(r'luaL_error\(L,\s*"([^"]+)"', body)) | set(re.findall(r'luaL_argerror\(L,\s*\w+,\s*"([^"]+)"', body)))
    pushes = []
    for m in re.finditer(r'lua_(push\w+|createtable|newtable)\([^;]*\);\s*(?:lua_setfield[^;]*;\s*)?return\s+([12])\s*;', body):
        pushes.append(m.group(1))
    returns = set()
    for p in pushes:
        returns.add({'pushinteger': 'integer', 'pushboolean': 'boolean', 'pushstring': 'string', 'pushlstring': 'string',
                     'pushnumber': 'number', 'createtable': 'table', 'newtable': 'table', 'pushvalue': 'any',
                     'pushnil': 'nil'}.get(p, 'any'))
    if re.search(r'return\s+0\s*;', funcs[fn]['body']) and not returns:
        returns.add('nothing')
    if re.search(r'return\s+2\s*;', funcs[fn]['body']) and 'failWith' not in funcs[fn]['body']:
        returns.add('2 values')
    ordered = [params[i] for i in sorted(params)]
    # print-like bindings walk every argument (n = lua_gettop(L); for i = 1..n).
    vararg = not ordered and re.search(r'=\s*lua_gettop\(L\);\s*//?.*\n?.*for\s*\(\s*int\s+\w+\s*=\s*1', body) is not None
    vararg = vararg or (not ordered and re.search(r'const\s+int\s+n\s*=\s*lua_gettop\(L\)', body) is not None)
    return {'params': ordered, 'vararg': vararg, 'permission': permission,
            'fails': [f[1:].lower() if f.startswith('k') else f for f in fails],
            'errors': errors, 'returns_inferred': sorted(returns)}


def wiring(install, tables):
    """Module -> table name, aliases, constants and sandbox facts from installApi()."""
    modules, aliases, constants = {}, {}, []
    for m in re.finditer(r'luaL_setfuncs\(L,\s*(k\w+),\s*0\)', install):
        modules.setdefault('bobo', m.group(1))
    seen_tables = {}
    for m in re.finditer(r'setFuncs\(L,\s*"([\w.]+)",\s*(k\w+)\)', install):
        name, table = 'bobo.' + m.group(1), m.group(2)
        if table in seen_tables:
            aliases[name] = seen_tables[table]
        else:
            seen_tables[table] = name
            modules[name] = table
    for m in re.finditer(r'lua_push(integer|string)\(L,\s*([^)]+)\);\s*lua_setfield\(L,\s*-2,\s*"(\w+)"\)', install):
        constants.append({'name': 'bobo.' + m.group(3), 'from': m.group(2).strip()})
    removed = re.findall(r'"(\w+)"', re.search(r'kRemoved\[\]\s*=\s*\{([^}]*)\}', install).group(1))
    if re.search(r'LUA_STRLIBNAME\);\s*lua_pushnil\(L\);\s*lua_setfield\(L,\s*-2,\s*"dump"\)', install):
        removed.append('string.dump')
    lib_names = {'LUA_GNAME': 'base', 'LUA_STRLIBNAME': 'string', 'LUA_TABLIBNAME': 'table', 'LUA_MATHLIBNAME': 'math',
                 'LUA_UTF8LIBNAME': 'utf8', 'LUA_IOLIBNAME': 'io', 'LUA_OSLIBNAME': 'os', 'LUA_DBLIBNAME': 'debug',
                 'LUA_COLIBNAME': 'coroutine', 'LUA_LOADLIBNAME': 'package'}
    libs = [lib_names.get(m, m) for m in re.findall(r'openLib\(L,\s*(LUA_\w+)', install)]
    replaced = re.findall(r'lua_register\(L,\s*"(\w+)",\s*(\w+)\)', install)
    unwired = [t for t in tables if t not in modules.values() and t not in seen_tables]
    return modules, aliases, constants, removed, libs, replaced, unwired


def events(vm):
    vm = strip_comments(vm)
    out = {}
    sw = vm[vm.index('void pushEvent'):]
    sw = sw[:sw.index('\n}\n')]
    for case in re.split(r'case\s+Event::Type::', sw)[1:]:
        types = re.findall(r'setStr\(L,\s*"type",\s*(?:isLong\s*\?\s*"(\w+)"\s*:\s*"(\w+)"|"(\w+)")', case)
        names = [n for t in types for n in t if n]
        fields = {}
        for kind, field in re.findall(r'set(Str|Int|Bool)\(L,\s*"(\w+)"', case):
            if field != 'type':
                fields[field] = {'Str': 'string', 'Int': 'integer', 'Bool': 'boolean'}[kind]
        for n in names:
            out.setdefault(n, {}).update(fields)
    if 'setStr(L, "type", "timer")' in vm:
        out['timer'] = {'id': 'integer'}
    # Tap / LongTap share one case: a hit region turns them into "action" (id, index, long); otherwise x, y only.
    for t in ('tap', 'long_tap'):
        if t in out:
            out[t] = {k: v for k, v in out[t].items() if k in ('x', 'y')}
    return out


def capabilities(api_body):
    always = re.findall(r'"([\w.]+)"', re.search(r'kAlways\[\]\s*=\s*\{([^}]*)\}', api_body).group(1))
    other = re.findall(r'!strcmp\(cap,\s*"([\w.]+)"\)', api_body)
    vm = strip_comments((SRC / 'LuaVm.cpp').read_text(encoding='utf-8'))
    # API 8 advertises the keys exposed by the claim ABI, not every legacy Key enum member.
    helper = 'claimKeyName' if 'claimKeyBit' in api_body else 'keyName'
    names = block(vm, vm.index('{', vm.index('const char* ' + helper + '(')))
    keys = re.findall(r'case\s+[\w:]+:\s*return\s+"(\w+)"', names)
    caps = list(dict.fromkeys(always + other + ['key.' + k for k in keys]))
    return caps


def generate():
    files = sorted(SRC.glob('*.cpp'))
    funcs, tables, raw_all = {}, {}, ''
    for f in files:
        code = strip_comments(f.read_text(encoding='utf-8'))
        raw_all += code
        funcs.update(c_functions(code, f.name))
        tables.update(reg_tables(code))
    facts = header_facts()
    install = block(raw_all, raw_all.index('{', raw_all.index('void installApi(lua_State* L)')))
    modules, aliases, constants, removed, libs, replaced, unwired = wiring(install, tables)
    notes = json.loads(NOTES.read_text(encoding='utf-8')) if NOTES.exists() else {}
    fnotes = notes.get('functions', {})
    out_funcs, warnings = [], []
    if unwired:
        warnings.append(f'luaL_Reg tables not wired by setFuncs in installApi: {", ".join(unwired)}')
    for module, table in modules.items():
        for lua_name, cfn in tables.get(table, []):
            name = f'{module}.{lua_name}'
            if cfn not in funcs:
                warnings.append(f'{name}: C function {cfn} not found')
                continue
            inf = infer(cfn, funcs, facts['permissions'])
            note = fnotes.get(name, {})
            params = inf['params']
            for p in note.get('params', []):
                # A note may name / describe an inferred parameter, or add one the code reads indirectly.
                match = next((q for q in params if q['index'] == p.get('index')), None)
                if match:
                    match.update({k: v for k, v in p.items() if k != 'fields'})
                    for fk, fv in (p.get('fields') or {}).items():
                        match.setdefault('fields', {}).setdefault(fk, {}).update(fv)
                    for k in [k for k, v in match.items() if v is None]:
                        del match[k]  # a note can drop an inferred key ("values": null)
                else:
                    params.append(dict(p, inferred=False))
            if name == 'bobo.buttons.claim':
                # Extract the names from the committed VM; never turn generator policy into a firmware claim.
                params[0]['fields']['keys']['items'] = [k[4:] for k in capabilities(funcs['l_has']['body']) if k.startswith('key.')]
            params.sort(key=lambda q: q['index'])
            entry = {
                'name': name, 'module': module, 'c': cfn, 'file': f"lib/BoboLua/src/{funcs[cfn]['file']}",
                'line': funcs[cfn]['line'], 'since': note.get('since', facts['api_level']),
                'status': note.get('status', 'implemented'),
                'permission': inf['permission'], 'params': params, 'vararg': note.get('vararg', inf['vararg']),
                'returns': note.get('returns') or ' | '.join(inf['returns_inferred']) or None,
                'fails': inf['fails'], 'errors': inf['errors'],
                'doc': note.get('doc'), 'example': note.get('example'), 'deprecated': note.get('deprecated'),
            }
            if not note:
                warnings.append(f'{name}: no entry in lua-api.notes.json (inferred only)')
            out_funcs.append(entry)
    for name in fnotes:
        if fnotes[name].get('since', 7) <= facts['api_level'] and not any(f['name'] == name for f in out_funcs):
            warnings.append(f'notes describe {name}, which the code does not bind')
    constants_out = []
    for c in constants:
        value = facts['api_level'] if c['from'] == 'kApiLevel' else ('Lua 5.5.1' if c['from'] == 'LUA_RELEASE' else c['from'])
        constants_out.append({'name': c['name'], 'value': value, 'doc': notes.get('constants', {}).get(c['name'])})
    api_cpp = strip_comments((SRC / 'LuaApi.cpp').read_text(encoding='utf-8'))
    has_body = block(api_cpp, api_cpp.index('{', api_cpp.index('int l_has(lua_State* L)')))
    data = {
        'schema': SCHEMA,
        'generated_by': 'app-sdk/tools/gen_lua_api.py',
        'sources': [f'lib/BoboLua/src/{f.name}' for f in files] + ['lib/BoboLua/include/BoboLua.h', 'lib/BoboLua/src/LuaInternal.h'],
        'source_sha256': hashlib.sha256(b''.join(f.read_text(encoding='utf-8').encode() for f in files + [HEADER, INTERNAL])).hexdigest()[:16],
        'api_level': facts['api_level'],
        'lua': 'Lua 5.5.1',
        'limits': facts['limits'],
        'sandbox': {'libs': libs, 'removed': removed, 'replaced': [r[0] for r in replaced],
                    'collectgarbage': ['count', 'collect', 'step'],
                    'absent': ['io', 'os', 'debug', 'package', 'coroutine', 'loadstring']},
        'callbacks': notes.get('callbacks', {}),
        'events': events((SRC / 'LuaVm.cpp').read_text(encoding='utf-8')),
        'capabilities': capabilities(has_body),
        'permissions': {v['name']: {'bit': v['bit'], 'aliases': ['reader'] if v['name'] == 'reader.open' else []}
                        for v in facts['permissions'].values()},
        'status_codes': [s for s in facts['status_codes'] if s != 'ok'],
        'enums': ENUMS,
        'aliases': aliases,
        'modules': {m: {'doc': notes.get('modules', {}).get(m)} for m in modules},
        'constants': constants_out,
        'functions': out_funcs,
    }
    return data, warnings


# ---------------------------------------------------------------- markdown
def signature(f):
    parts = []
    for p in f['params']:
        s = p['name']
        if p.get('fields'):
            s = '{' + ', '.join(f'{k}=' for k in p['fields']) + '}'
        parts.append(s if p.get('required') else f'[{s}]')
    return f"{f['name']}({', '.join(parts)})"


def markdown(data):
    lines = [
        '# 轻应用 Lua API 参考（自动生成）', '',
        f"由 `app-sdk/tools/gen_lua_api.py` 从 `lib/BoboLua` 的代码生成，不要手改；说明文字在 `app-sdk/ai/lua-api.notes.json`。"
        f" API 级别 {data['api_level']}，{data['lua']}，源码指纹 `{data['source_sha256']}`。",
        '## 限制', '', '| 项 | 值 |', '|---|---|',
    ]
    for k, v in data['limits'].items():
        lines.append(f'| `{k}` | {v} |')
    sb = data['sandbox']
    lines += ['', '## 沙盒', '',
              f"- 开放的库：{', '.join(sb['libs'])}", f"- 去掉：{', '.join(sb['removed'])}；没有：{', '.join(sb['absent'])}",
              f"- 改写：{', '.join(sb['replaced'])}（print 写日志；collectgarbage 只接受 {'/'.join(sb['collectgarbage'])}）", '',
              '## 回调与事件', '']
    if data['api_level'] >= 8:
        lines += ['`key` 的 `gesture`、`claimed=true` 仅对借到的事件有保证；普通事件看 `long`，`source` 仅改写时存在。', '']
    for k, v in data['callbacks'].items():
        lines.append(f'- `{k}`：{v}')
    lines += ['', '| e.type | 字段 |', '|---|---|']
    for t, fields in data['events'].items():
        lines.append(f"| `{t}` | {', '.join(f'`{k}`: {v}' for k, v in fields.items()) or '—'} |")
    lines += ['', f"能力名（`bobo.has`）：{', '.join(f'`{c}`' for c in data['capabilities'])}", '',
              f"失败原因：{', '.join(f'`{s}`' for s in data['status_codes'])}（失败的调用返回 `nil, reason`）", '']
    if data['aliases']:
        lines.append('别名：' + '，'.join(f'`{a}` = `{b}`' for a, b in data['aliases'].items()))
        lines.append('')
    for c in data['constants']:
        lines.append(f"- `{c['name']}` = `{c['value']}`" + (f"：{c['doc']}" if c.get('doc') else ''))
    by_module = {}
    for f in data['functions']:
        by_module.setdefault(f['module'], []).append(f)
    for module, fs in by_module.items():
        doc = data['modules'].get(module, {}).get('doc')
        lines += ['', f'## `{module}`', ''] + ([doc, ''] if doc else [])
        for f in fs:
            tag = []
            if f['permission']:
                tag.append(f"权限 `{f['permission']}`")
            if f['status'] != 'implemented':
                tag.append(f"**{f['status']}**")
            if f['since'] != data['api_level']:
                tag.append(f"API {f['since']}")
            if f.get('deprecated'):
                tag.append(f"不推荐：{f['deprecated']}")
            lines.append(f"### `{signature(f)}`" + (f"  （{'，'.join(tag)}）" if tag else ''))
            lines.append('')
            if f.get('doc'):
                lines += [f['doc'], '']
            for p in f['params']:
                desc = f"- `{p['name']}`：{p['type']}{'' if p.get('required') else '，可选'}"
                if p.get('default'):
                    desc += f"，默认 `{p['default']}`"
                if p.get('values'):
                    desc += f"，取值 {' / '.join(f'`{v}`' for v in p['values'])}"
                if p.get('checks'):
                    desc += f"（{'；'.join(p['checks'])}）"
                if p.get('doc'):
                    desc += f"。{p['doc']}"
                lines.append(desc)
                for k, fv in (p.get('fields') or {}).items():
                    d = f"  - `{k}`：{fv.get('type', 'any')}"
                    if fv.get('values'):
                        d += f"，取值 {' / '.join(f'`{v}`' for v in fv['values'])}"
                    if fv.get('items'):
                        d += '，元素：' + ' / '.join(f"`{v}`" for v in fv['items'])
                    if fv.get('default'):
                        d += f"，默认 `{fv['default']}`"
                    if fv.get('doc'):
                        d += f"。{fv['doc']}"
                    lines.append(d)
            if f.get('returns'):
                lines.append(f"- 返回：{f['returns']}")
            if f['fails']:
                lines.append(f"- 失败：`nil, reason`（{', '.join(f['fails'])}）")
            if f.get('example'):
                lines += ['', '```lua', f['example'], '```']
            lines.append('')
    return '\n'.join(lines).rstrip() + '\n'


# ---------------------------------------------------------------- docs consistency
def documented_names(md_path):
    """bobo.* function names listed in section 5 of API7.md / API8.md tables."""
    names, module = set(), None
    in5 = False
    for line in md_path.read_text(encoding='utf-8').splitlines():
        if line.startswith('## '):
            in5 = line.startswith('## 5')
            module = None
            continue
        if not in5:
            continue
        m = re.match(r'###\s+5[\w.]*\s+.*?`(bobo(?:\.\w+)?)`', line)
        if line.startswith('### '):
            module = m.group(1) if m else None
            continue
        if not line.startswith('|') or line.startswith('|---'):
            continue
        cell = line.split('|')[1]
        last_module = module
        for tok in re.findall(r'`([^`]+)`', cell):
            fm = re.match(r'^([a-z_][\w./]*)\s*([({]|$)', tok.strip())
            if not fm:
                continue
            call = fm.group(2)
            for nm in filter(None, fm.group(1).split('/')):
                if nm.startswith('bobo.'):
                    full = nm
                elif not call or nm in ('print',):
                    continue  # a bare word, or a Lua global listed beside its bobo twin
                elif '.' in nm:
                    full = 'bobo.' + nm  # "alarm.cancel(id)" inside the bobo.alarm row
                elif last_module:
                    full = f'{last_module}.{nm}'
                else:
                    continue
                names.add(full)
                if full.count('.') >= 2:
                    last_module = full.rsplit('.', 1)[0]
    return names


def consistency(data):
    errors, notes = [], []
    code = {f['name'] for f in data['functions']} | {c['name'] for c in data['constants']}
    code |= {a + n[len(b):] for a, b in data['aliases'].items() for n in list(code) if n.startswith(b + '.')}
    for doc in DOCS:
        if not doc.exists():
            continue
        # API8.md documents its additions as qualified Lua calls throughout, not in API7.md's tables.
        names = (set(re.findall(r'\bbobo(?:\.\w+)+(?=\s*[({])', doc.read_text(encoding='utf-8')))
                 if doc.name == 'API8.md' else documented_names(doc))
        for n in sorted(names - code):
            errors.append(f'{doc.name}: documents {n}, which lib/BoboLua does not bind')
        level = 7 if doc.name == 'API7.md' else 8
        for f in data['functions']:
            if f['since'] == level and f['name'] not in names:
                errors.append(f'{doc.name}: {f["name"]} is bound (API {f["since"]}) but not documented')
        notes.append(f'{doc.name}: {len(names)} names checked')
    return errors, notes


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args()
    data, warnings = generate()
    errors, doc_notes = consistency(data)
    text_json = json.dumps(data, ensure_ascii=False, indent=1) + '\n'
    text_md = markdown(data)
    for w in warnings:
        print('warning:', w)
    if a.check:
        bad = 0
        for path, text in ((OUT_JSON, text_json), (OUT_MD, text_md)):
            if not path.exists() or path.read_text(encoding='utf-8').replace('\r\n', '\n') != text:
                print(f'stale: {path.relative_to(ROOT)} (run app-sdk/tools/gen_lua_api.py)')
                bad += 1
        for n in doc_notes:
            print(n)
        for e in errors:
            print('ERROR', e)
        sys.exit(1 if bad or errors else 0)
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    OUT_JSON.write_text(text_json, encoding='utf-8', newline='\n')
    OUT_MD.write_text(text_md, encoding='utf-8', newline='\n')
    print(f"-> {OUT_JSON.relative_to(ROOT)} ({len(data['functions'])} functions, API {data['api_level']})")
    print(f'-> {OUT_MD.relative_to(ROOT)}')


if __name__ == '__main__':
    main()
