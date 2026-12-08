"""Generate app-sdk/docs/reference/api.md, the reference of the ELF (native C) app API.

usage: python app-sdk/tools/gen_api_docs.py [--check] [--root DIR] [--out FILE] [--cc COMPILER]

What exists and since which API level comes from two files only:
  include/bobo_app.h   declarations and their comments. A section header comment
                       "/* ---- API N: title ---" sets the level of what follows it; sections
                       without "API N" are level 1. An enum member whose comment starts with
                       "API N" (or an enum whose leading comment does) is level N. In the libc
                       section a name may carry "(API N)".
  host_symbols.json    what the firmware exports (kind bobo / libc / libgcc) and its "since".
Any disagreement between the two is an error. docs/spec.md is read only for the "first firmware
build" column of its level table (section 5.1).

The Chinese text (groups, descriptions, parameter meanings, notes, examples) is api_docs_zh.py
next to this script. It is checked against the header too: an entry for a function the header
does not declare, parameter names that differ from the declaration, or an example that uses a
bobo_*/BOBO_* name the header does not define, or calls a function that is not exported, is an
error. A function no group claims is listed under "其他" and one without a Chinese entry is
documented from its header comment; both are warnings, so a new API level renders without
touching this script.

  --check      generate in memory; exit 1 on an error or when api.md is out of date
  --root DIR   another checkout (its repository root or its app-sdk folder); reads its header,
               host_symbols.json and spec.md and writes its api.md (unless --out)
  --out FILE   write the Markdown to FILE instead
  --cc CC      also compile every example with CC -fsyntax-only against the header
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from bisect import bisect_right
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import api_docs_zh as zh  # noqa: E402

SECTION_RE = re.compile(r'^\s*(?:/\*+|\*)\s*-{4}\s+(.*?)\s*-*\s*(?:\*/)?\s*$')
LEVEL_RE = re.compile(r'^\s*API\s+(\d+)\b')
FUNC_RE = re.compile(r'^[ \t]*(?P<ret>(?:const\s+)?[A-Za-z_]\w*\s*\**)\s*(?P<name>bobo_\w+)\s*\((?P<params>[^;{}]*?)\)\s*;',
                     re.M)
ENUM_RE = re.compile(r'\benum\s*(?:\w+\s*)?\{(?P<body>.*?)\}\s*;', re.S)
STRUCT_RE = re.compile(r'\btypedef\s+struct\s*\w*\s*\{(?P<body>.*?)\}\s*(?P<name>\w+)\s*;', re.S)
DEFINE_RE = re.compile(r'^[ \t]*#define[ \t]+(?P<name>[A-Z_][A-Z0-9_]*)[ \t]+(?P<value>[^\n]*?)[ \t]*$', re.M)
PRIVATE_RE = re.compile(r'[A-Za-z]:[\\/][A-Za-z]|/Users/|/home/|\\Users\\|[\w.+-]+@[\w-]+\.[A-Za-z]{2,}')
C_WORDS = {'if', 'for', 'while', 'switch', 'return', 'sizeof', 'do', 'else', 'case', 'break', 'continue'}
C_TYPES = r'(?:void|int|bool|char|short|long|unsigned|size_t|float|double|u?int(?:8|16|32|64)_t|bobo_\w+_t)'


class Problems:
    def __init__(self):
        self.errors, self.warnings = [], []

    def error(self, msg):
        self.errors.append(msg)

    def warn(self, msg):
        self.warnings.append(msg)


class Obj:
    def __init__(self, **kw):
        self.__dict__.update(kw)


def comment_lines(text):
    """The words of a /* */ comment, one entry per line."""
    out = []
    for ln in text.split('\n'):
        ln = re.sub(r'^\s*/\*+\s?', '', ln)
        ln = re.sub(r'^\s*\*(?!/)\s?', '', ln)
        ln = re.sub(r'\s*\*+/\s*$', '', ln)
        out.append(ln.rstrip())
    while out and not out[0]:
        out.pop(0)
    while out and not out[-1]:
        out.pop()
    return out


def plain(text):
    return ' '.join(' '.join(comment_lines(text)).split())


def norm_type(t):
    t = ' '.join(t.split())
    t = re.sub(r'\s*\*', '*', t)
    return t


def split_top(s, sep=','):
    parts, depth, cur = [], 0, ''
    for ch in s:
        if ch in '([':
            depth += 1
        elif ch in ')]':
            depth -= 1
        if ch == sep and depth == 0:
            parts.append(cur)
            cur = ''
        else:
            cur += ch
    parts.append(cur)
    return parts


class Header:
    def __init__(self, text):
        self.text = text.replace('\r\n', '\n')
        self.line_starts = [0] + [m.end() for m in re.finditer('\n', self.text)]
        code = list(self.text)
        self.comments = []
        for m in re.finditer(r'/\*.*?\*/', self.text, re.S):
            for i in range(m.start(), m.end()):
                if code[i] != '\n':
                    code[i] = ' '
            self.comments.append(Obj(start=m.start(), end=m.end(), text=m.group(0), line=self.line_of(m.start()),
                                     end_line=self.line_of(m.end() - 1)))
        self.code = ''.join(code)
        for c in self.comments:
            c.trailing = self.code[self.line_starts[c.line]:c.start].strip() != ''
            c.section = any(SECTION_RE.match(ln) for ln in c.text.split('\n'))
        self.sections = self._sections()
        self.funcs = self._funcs()
        self.enums = self._enums()
        self.structs = self._structs()
        self.defines = self._defines()

    def line_of(self, pos):
        return bisect_right(self.line_starts, pos) - 1

    def raw_lines(self, first, last):
        return self.text.split('\n')[first:last + 1]

    def section_at(self, pos):
        found = None
        for s in self.sections:
            if s.pos <= pos:
                found = s
        return found or Obj(title='', since=1, intro='', pos=0)

    def leading(self, line):
        for c in self.comments:
            if not c.trailing and not c.section and c.end_line == line - 1:
                return c
        return None

    def trailing(self, line, after):
        for c in self.comments:
            if c.trailing and c.line == line and c.start >= after:
                return c
        return None

    def _sections(self):
        out = []
        for c in self.comments:
            pos = c.start
            current = None
            for ln in c.text.split('\n'):
                m = SECTION_RE.match(ln)
                if m:
                    title = m.group(1).rstrip('-').strip()
                    lv = LEVEL_RE.match(title)
                    current = Obj(title=title, since=int(lv.group(1)) if lv else 1, intro_lines=[], pos=pos)
                    out.append(current)
                elif current is not None:
                    current.intro_lines.append(ln)
                pos += len(ln) + 1
        for s in out:
            s.intro = ' '.join(' '.join(comment_lines('\n'.join(s.intro_lines))).split())
        return out

    def _funcs(self):
        out = []
        for m in FUNC_RE.finditer(self.code):
            first, last = self.line_of(m.start('ret')), self.line_of(m.end() - 1)
            lead = self.leading(first)
            trail = self.trailing(last, m.end())
            params = []
            ptext = ' '.join(m.group('params').split())
            if ptext not in ('', 'void'):
                for p in split_top(ptext):
                    p = p.strip()
                    if p == '...':
                        params.append(Obj(name='...', type='...'))
                        continue
                    pm = re.match(r'^(.*?)([A-Za-z_]\w*)\s*(\[[^\]]*\])?$', p)
                    ptype, pname = (pm.group(1).strip(), pm.group(2)) if pm else ('', p)
                    if not ptype or pname in ('int', 'char', 'void', 'bool', 'size_t'):
                        ptype, pname = p, ''
                    params.append(Obj(name=pname, type=norm_type(ptype + (pm.group(3) or '' if pm else ''))))
            context = None
            if lead is None and trail is None:  # the comment above a run of declarations
                lines = self.text.split('\n')
                line = first - 1
                while line >= 0 and lines[line].strip() and context is None:
                    context = self.leading(line + 1) if self.leading(line + 1) is not None and \
                        self.leading(line + 1).end_line == line else None
                    line -= 1
            display = []
            if lead is not None:
                display += self.raw_lines(lead.line, lead.end_line)
            display += self.raw_lines(first, last)
            sec = self.section_at(m.start())
            out.append(Obj(name=m.group('name'), ret=norm_type(m.group('ret')), params=params, section=sec,
                           since=sec.since, lead=lead, trail=trail, context=context, display=display,
                           pos=m.start()))
        return out

    def _enums(self):
        out = []
        for m in ENUM_RE.finditer(self.code):
            first = self.line_of(m.start())
            lead = self.leading(first)
            sec = self.section_at(m.start())
            enum_since = sec.since
            if lead is not None:
                lv = LEVEL_RE.match(plain(lead.text))
                if lv:
                    enum_since = int(lv.group(1))
            members, pos, value = [], m.start('body'), -1
            known = {}
            for e in out:
                for mem in e.members:
                    known[mem.name] = mem.value
            for part in m.group('body').split(','):
                s = part.strip()
                if s:
                    pm = re.match(r'([A-Za-z_]\w*)\s*(?:=\s*(.+))?$', s, re.S)
                    name, expr = pm.group(1), (' '.join(pm.group(2).split()) if pm.group(2) else None)
                    at = pos + (len(part) - len(part.lstrip()))
                    value = eval_expr(expr, known) if expr else (value + 1 if value is not None else None)
                    known[name] = value
                    members.append(Obj(name=name, expr=expr, value=value, line=self.line_of(at), pos=at))
                pos += len(part) + 1
            per_line = {}
            for mem in members:
                per_line.setdefault(mem.line, []).append(mem)
            note = None
            for mem in members:
                c = self.trailing(mem.line, mem.pos)
                text = plain(c.text) if c else ''
                if c is not None and len(per_line[mem.line]) > 1:
                    note, text = text, ''
                mem.comment = text
                lv = LEVEL_RE.match(text)
                mem.since = int(lv.group(1)) if lv else enum_since
            out.append(Obj(members=members, lead=lead, note=note, section=sec, since=enum_since, pos=m.start()))
        return out

    def _structs(self):
        out = []
        for m in STRUCT_RE.finditer(self.code):
            fields, pos = [], m.start('body')
            for part in m.group('body').split(';'):
                s = part.strip()
                if s:
                    pieces = split_top(s)
                    fm = re.match(r'^(.*?)([A-Za-z_]\w*)\s*(\[[^\]]*\])?$', pieces[0].strip(), re.S)
                    base = norm_type(fm.group(1))
                    at = pos + part.index(fm.group(2), len(part) - len(part.lstrip()))
                    line = self.line_of(at)
                    c = self.trailing(line, at)
                    ctext = plain(c.text) if c else ''
                    fields.append(Obj(name=fm.group(2), type=norm_type(base + (fm.group(3) or '')), comment=ctext))
                    for extra in pieces[1:]:
                        em = re.match(r'^\s*(\**)\s*([A-Za-z_]\w*)\s*(\[[^\]]*\])?\s*$', extra)
                        if em:
                            fields.append(Obj(name=em.group(2), type=norm_type(base.rstrip('*') + em.group(1) +
                                                                                (em.group(3) or '')), comment=ctext))
                pos += len(part) + 1
            first, last = self.line_of(m.start()), self.line_of(m.end() - 1)
            out.append(Obj(name=m.group('name'), fields=fields, lead=self.leading(first),
                           display=self.raw_lines(first, last), section=self.section_at(m.start()), pos=m.start()))
        return out

    def _defines(self):
        out = []
        for m in DEFINE_RE.finditer(self.code):
            line = self.line_of(m.start())
            c = self.trailing(line, m.start('value')) or self.leading(line)
            sec = self.section_at(m.start())
            out.append(Obj(name=m.group('name'), value=m.group('value').strip(), comment=plain(c.text) if c else '',
                           section=sec, since=sec.since, pos=m.start()))
        return out


def eval_expr(expr, known):
    if expr is None:
        return None
    e = re.sub(r'\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\b', r'\1', expr)

    def name(m):
        v = known.get(m.group(0))
        return str(v) if v is not None else m.group(0)
    e = re.sub(r'\b[A-Za-z_]\w*\b', name, e)
    if not re.fullmatch(r'[0-9xXa-fA-F\s<>|&()+\-~*]+', e):
        return None
    try:
        return int(eval(e, {'__builtins__': {}}, {}))  # digits and operators only (checked above)
    except Exception:
        return None


# ---------------------------------------------------------------------------------------------
# Consistency


def libc_from_header(h):
    for s in h.sections:
        if s.title.lower().startswith('libc'):
            text = s.intro.split('Declare')[0]
            levels = {n: int(v) for n, v in re.findall(r'\b([a-z_]\w*)\s*\(API\s+(\d+)\)', text)}
            text = re.sub(r'\([^)]*\)', ' ', text)
            names = [w for w in re.findall(r'\b[a-z_][a-z0-9_]*\b', text)]
            return {n: levels.get(n, s.since) for n in names}, s
    return {}, None


def check(h, sym, p):
    funcs = {f.name: f for f in h.funcs}
    exported = {}
    for s in sym.get('symbols', []):
        if s['name'] in exported:
            p.error(f"host_symbols.json lists {s['name']} twice")
        exported[s['name']] = s
    api = sym.get('api')
    defines = {d.name: d for d in h.defines}
    if 'BOBO_APP_API' not in defines:
        p.error('bobo_app.h has no #define BOBO_APP_API')
    elif str(defines['BOBO_APP_API'].value) != str(api):
        p.error(f"BOBO_APP_API is {defines['BOBO_APP_API'].value} in bobo_app.h, host_symbols.json says api {api}")
    for name, f in funcs.items():
        s = exported.get(name)
        if s is None:
            p.error(f'{name} is declared in bobo_app.h but host_symbols.json does not export it')
        elif s.get('kind') != 'bobo':
            p.error(f"{name} is a bobo_* function in bobo_app.h but kind {s.get('kind')} in host_symbols.json")
        elif s['since'] != f.since:
            p.error(f"{name}: API {f.since} in bobo_app.h (section \"{f.section.title}\"), "
                    f"since {s['since']} in host_symbols.json")
    for name, s in exported.items():
        if s.get('kind') == 'bobo' and name not in funcs:
            p.error(f'{name} is exported (host_symbols.json) but not declared in bobo_app.h')
        if s.get('kind') not in ('bobo', 'libc', 'libgcc'):
            p.error(f"{name}: unknown kind {s.get('kind')} in host_symbols.json")
        if isinstance(api, int) and s['since'] > api:
            p.error(f"{name}: since {s['since']} is above the firmware level {api}")
    libc, libc_sec = libc_from_header(h)
    json_libc = {n: s for n, s in exported.items() if s.get('kind') == 'libc'}
    if libc_sec is None:
        p.error('bobo_app.h has no "---- libc subset" section')
    for n in sorted(set(libc) - set(json_libc)):
        p.error(f'{n} is in the libc list of bobo_app.h but host_symbols.json does not export it')
    for n in sorted(set(json_libc) - set(libc)):
        p.error(f'{n} is exported as libc (host_symbols.json) but not in the libc list of bobo_app.h')
    for n in sorted(set(libc) & set(json_libc)):
        if libc[n] != json_libc[n]['since']:
            p.error(f"{n}: API {libc[n]} in bobo_app.h's libc list, since {json_libc[n]['since']} in host_symbols.json")
    gcc_sec = next((s for s in h.sections if 'compiler helper' in s.title.lower()), None)
    gcc = {n: s for n, s in exported.items() if s.get('kind') == 'libgcc'}
    if gcc and gcc_sec is None:
        p.error('host_symbols.json exports libgcc helpers but bobo_app.h has no "compiler helpers" section')
    if gcc_sec is not None:
        for n in re.findall(r'\b__\w+\b', gcc_sec.intro):
            if n not in gcc:
                p.error(f'bobo_app.h names the compiler helper {n}, which host_symbols.json does not export')
        for n, s in gcc.items():
            if s['since'] != gcc_sec.since:
                p.error(f"{n}: since {s['since']} in host_symbols.json, the compiler helpers section of bobo_app.h "
                        f"says API {gcc_sec.since}")
    return funcs, exported


def known_names(h):
    names = {f.name for f in h.funcs} | {s.name for s in h.structs} | {d.name for d in h.defines}
    for e in h.enums:
        names |= {m.name for m in e.members}
    return names


def strip_c(code):
    code = re.sub(r'/\*.*?\*/', ' ', code, flags=re.S)
    code = re.sub(r'//[^\n]*', ' ', code)
    code = re.sub(r'"(?:\\.|[^"\\])*"', '""', code)
    return re.sub(r"'(?:\\.|[^'\\])*'", "0", code)


def check_example(where, example, h, callable_, p):
    code = strip_c(example)
    known = known_names(h)
    for tok in sorted(set(re.findall(r'\b(?:bobo|BOBO)_\w+\b', code))):
        if tok not in known:
            p.error(f'{where}: the example uses {tok}, which bobo_app.h does not define')
    local = set(re.findall(r'\b' + C_TYPES + r'\s*\**\s*([A-Za-z_]\w*)\s*\(', code))
    for call in sorted(set(re.findall(r'\b([A-Za-z_]\w*)\s*\(', code))):
        if call not in callable_ and call not in C_WORDS and call not in local and not re.fullmatch(C_TYPES, call):
            p.error(f'{where}: the example calls {call}, which the firmware does not export')


def check_zh(h, exported, p):
    funcs = {f.name: f for f in h.funcs}
    callable_ = set(funcs) | {n for n, s in exported.items() if s.get('kind') == 'libc'}
    for name, d in zh.FUNCS.items():
        f = funcs.get(name)
        if f is None:
            p.error(f'api_docs_zh.py documents {name}, which bobo_app.h does not declare')
            continue
        want = [q.name for q in f.params]
        if sorted(d.get('params', {})) != sorted(want):
            p.error(f"api_docs_zh.py: parameters of {name} are {sorted(d.get('params', {}))}, bobo_app.h declares {want}")
        if f.ret == 'void' and d.get('returns'):
            p.warn(f'api_docs_zh.py: {name} returns void but has a "returns" text')
        if f.ret != 'void' and not d.get('returns'):
            p.warn(f'api_docs_zh.py: {name} returns {f.ret} but has no "returns" text')
        if d.get('example'):
            check_example(name, d['example'], h, callable_, p)
        else:
            p.warn(f'api_docs_zh.py: {name} has no example')
    for name in funcs:
        if name not in zh.FUNCS:
            p.warn(f'{name}: no Chinese entry in api_docs_zh.py, documented from its bobo_app.h comment')
    for g in zh.GROUPS:
        for name in g['funcs']:
            if name not in funcs:
                p.error(f"api_docs_zh.py: group {g['name']} lists {name}, which bobo_app.h does not declare")
        if g.get('example'):
            check_example(f"group {g['name']}", g['example'], h, callable_ | {'app_main'}, p)
    members = set()
    for e in h.enums:
        members |= {m.name for m in e.members}
    for name in zh.CONSTS:
        if name not in members:
            p.error(f'api_docs_zh.py describes the constant {name}, which bobo_app.h does not define')
    for name in zh.ENUMS:
        if name not in members:
            p.error(f'api_docs_zh.py describes an enum starting with {name}, which bobo_app.h does not define')
    for e in h.enums:
        missing = [m.name for m in e.members if m.name not in zh.CONSTS]
        if missing:
            p.warn(f"{len(missing)} constants without Chinese text in api_docs_zh.py (bobo_app.h comments used): "
                   f"{', '.join(missing)}")
    defines = {d.name for d in h.defines}
    for name in zh.DEFINES:
        if name not in defines:
            p.error(f'api_docs_zh.py describes the macro {name}, which bobo_app.h does not define')
    structs = {s.name: s for s in h.structs}
    for name, d in zh.STRUCTS.items():
        s = structs.get(name)
        if s is None:
            p.error(f'api_docs_zh.py describes the struct {name}, which bobo_app.h does not define')
        elif sorted(d['fields']) != sorted(f.name for f in s.fields):
            p.error(f"api_docs_zh.py: fields of {name} are {sorted(d['fields'])}, bobo_app.h has "
                    f"{sorted(f.name for f in s.fields)}")
    for name, s in exported.items():
        if s.get('kind') == 'libc' and name not in zh.LIBC:
            p.warn(f'{name}: libc function without a prototype in api_docs_zh.py')
        if s.get('kind') == 'libgcc' and name not in zh.LIBGCC:
            p.warn(f'{name}: compiler helper without a meaning in api_docs_zh.py')


def group_functions(h, p):
    groups = [dict(g, members=[]) for g in zh.GROUPS]
    other = dict(zh.OTHER_GROUP, members=[])
    for f in h.funcs:
        hits = [g for g in groups if f.name in g['funcs']]
        if len(hits) > 1:
            p.error(f"api_docs_zh.py: {f.name} is listed in more than one group: {', '.join(g['name'] for g in hits)}")
        if not hits:  # then the first group whose prefix matches
            hits = [g for g in groups if any(f.name.startswith(x) for x in g['prefixes'])]
        if hits:
            hits[0]['members'].append(f)
        else:
            other['members'].append(f)
            p.warn(f'{f.name}: no group in api_docs_zh.py GROUPS claims it, listed under the "other" group')
    return [g for g in groups + [other] if g['members']]


def spec_builds(path):
    """{level: first firmware build} from the table of section 5.1 of docs/spec.md."""
    if not path.exists():
        return {}
    lines = path.read_text(encoding='utf-8').replace('\r\n', '\n').split('\n')
    out, inside, col = {}, False, None
    for ln in lines:
        if re.match(r'^#{2,4}\s*5\.1\b', ln):
            inside = True
            continue
        if inside and re.match(r'^#{1,4}\s', ln):
            break
        if inside and ln.startswith('|'):
            cells = [c.strip() for c in ln.strip().strip('|').split('|')]
            if col is None:
                col = next((i for i, c in enumerate(cells) if '构建号' in c or 'build' in c.lower()), None)
                continue
            if cells and re.fullmatch(r'\d+', cells[0]) and col is not None and col < len(cells):
                out[int(cells[0])] = cells[col]
    return out


# ---------------------------------------------------------------------------------------------
# Rendering


def cell(s):
    return str(s).replace('\n', ' ').replace('|', '\\|')


def table(head, rows):
    out = ['| ' + ' | '.join(head) + ' |', '|' + '---|' * len(head)]
    out += ['| ' + ' | '.join(cell(c) for c in r) + ' |' for r in rows]
    return out + ['']


def paragraphs(items):
    out = []
    for t in items if isinstance(items, list) else [items]:
        out += [t, '']
    return out


def dedent(lines):
    lines = list(lines)
    pad = min((len(ln) - len(ln.lstrip()) for ln in lines if ln.strip()), default=0)
    return [ln[pad:].rstrip() for ln in lines]


def level_note(n):
    return f'API 等级：{n}。' + ('所有固件都有。' if n == 1 else f'用到它的应用，`app.json` 的 `"api"` 至少写 {n}。')


def render_function(f, shown_sections):
    out = [f'### {f.name}', '', '```c'] + dedent(f.display) + ['```', '']
    d = zh.FUNCS.get(f.name)
    if d:
        out += [d['summary'], '']
    else:
        out += [zh.NO_ZH, '']
        if f.context is not None and f.lead is None:
            out += ['头文件里这组声明上方的注释：' + ' '.join(comment_lines(f.context.text)), '']
        if f.section.intro and f.section.title in shown_sections:
            out += [f'所在头文件分节：「{f.section.title}」（分节说明见上文）。', '']
        elif f.section.intro:
            shown_sections.add(f.section.title)
            out += [f'所在头文件分节「{f.section.title}」：{f.section.intro}', '']
    if f.params:
        rows = []
        for q in f.params:
            meaning = (d or {}).get('params', {}).get(q.name)
            if meaning is None:
                g = zh.GENERIC_PARAMS.get(q.name)
                meaning = g + zh.INFER if g else '见头文件注释'
            rows.append([f'`{q.name}`' if q.name else '（未命名）', '可变参数' if q.type == '...' else f'`{q.type}`', meaning])
        out += ['参数：', ''] + table(['参数', '类型', '含义'], rows)
    else:
        out += ['参数：无。', '']
    if f.ret == 'void':
        out += ['返回值：无。', '']
    else:
        ret = (d or {}).get('returns') or (plain(f.trail.text) if f.trail else '见头文件注释。')
        out += [f'返回值：`{f.ret}`，{ret}', '']
    out += [level_note(f.since), '']
    notes = (d or {}).get('notes') or []
    if notes:
        out += ['注意：', ''] + [f'- {n}' for n in notes] + ['']
    out += ['示例：', '']
    if d and d.get('example'):
        out += ['```c'] + d['example'].split('\n') + ['```', '']
    else:
        out += [zh.NO_EXAMPLE, '']
    return out


def value_text(m):
    if m.expr is None:
        return f'`{m.value}`' if m.value is not None else '—'
    if re.fullmatch(r'-?\d+', m.expr):
        return f'`{m.expr}`'
    return f'`{m.expr}`（{m.value}）' if m.value is not None else f'`{m.expr}`'


def common_prefix(names):
    if not names:
        return ''
    pre = os.path.commonprefix(names)
    return pre[:pre.rfind('_') + 1] if '_' in pre else pre


def render_constants(h):
    out = [f'## {zh.CONST_TITLE}', '', zh.CONST_INTRO, '']
    for e in h.enums:
        info = zh.ENUMS.get(e.members[0].name) if e.members else None
        prefix = common_prefix([m.name for m in e.members])
        title = info['title'] if info else f'{prefix} 开头的常量'
        out += [f'### {title}', '']
        intro = info['intro'] if info else ''
        if prefix and info:
            intro = f'`{prefix}*`：' + intro
        if not info and e.lead is not None:
            intro = plain(e.lead.text)
        if intro:
            out += [intro, '']
        if e.note:
            out += [f'头文件注释：{e.note}', '']
        rows = [[f'`{m.name}`', value_text(m), m.since, zh.CONSTS.get(m.name) or m.comment or '—'] for m in e.members]
        out += table(['常量', '值', 'API', '说明'], rows)
    if h.defines:
        out += ['### 宏', '']
        rows = [[f'`{d.name}`', f'`{d.value}`', d.since, zh.DEFINES.get(d.name) or d.comment or '—'] for d in h.defines]
        out += table(['宏', '值', 'API', '说明'], rows)
    for s in h.structs:
        info = zh.STRUCTS.get(s.name, {})
        out += [f'### {s.name}', '']
        if info.get('intro'):
            out += [info['intro'], '']
        elif s.lead is not None:
            out += [plain(s.lead.text), '']
        out += ['```c'] + dedent(s.display) + ['```', '']
        rows = [[f'`{f.name}`', f'`{f.type}`', info.get('fields', {}).get(f.name) or f.comment or '—'] for f in s.fields]
        out += table(['字段', '类型', '说明'], rows)
        out += [f'API 等级：{s.section.since}。', '']
    return out


def render(h, sym, builds, groups):
    symbols = sym['symbols']
    by_kind = {k: [s for s in symbols if s.get('kind') == k] for k in ('bobo', 'libc', 'libgcc')}
    fmt = dict(api=sym['api'], total=len(symbols), n_bobo=len(by_kind['bobo']), n_libc=len(by_kind['libc']),
               n_gcc=len(by_kind['libgcc']))
    out = [f'# {zh.TITLE}', ''] + paragraphs([t.format(**fmt) for t in zh.INTRO])

    out += ['## 总览', '']
    rows = [[g['name'], len(g['members']), g.get('brief', '')] for g in groups]
    rows += [[zh.LIBC_TITLE, len(by_kind['libc']), '内存、字符串、格式化、转换、排序'],
             [zh.LIBGCC_TITLE, len(by_kind['libgcc']), '`double`、64 位整数运算等（编译器调用）'],
             ['合计', len(symbols), '']]
    out += table(['分组', '函数数', '内容'], rows)

    out += ['## API 等级', '', zh.LEVELS_INTRO, '']
    levels = sorted({s['since'] for s in symbols})
    rows = []
    for lv in levels:
        parts = []
        names = [s['name'] for s in by_kind['bobo'] if s['since'] == lv]
        if names:
            parts.append('、'.join(f'`{n}`' for n in names))
        n_libc = len([s for s in by_kind['libc'] if s['since'] == lv])
        if n_libc:
            parts.append(f'libc {n_libc} 个')
        n_gcc = len([s for s in by_kind['libgcc'] if s['since'] == lv])
        if n_gcc:
            parts.append(f'编译器辅助函数 {n_gcc} 个')
        count = len([s for s in symbols if s['since'] == lv])
        rows.append([lv, count, '；'.join(parts), builds.get(lv, '—')])
    out += table(['API', '新增符号数', '新增符号', '首个固件构建号'], rows)

    out += [f'## {zh.COMPAT_TITLE}', ''] + [f'{i}. {t}' for i, t in enumerate(zh.COMPAT, 1)] + ['', zh.COMPAT_SOURCE, '']

    shown_sections = set()
    for g in groups:
        out += [f"## {g['name']}", ''] + paragraphs(g['intro'])
        if g.get('example'):
            out += ['```c'] + g['example'].split('\n') + ['```', '']
        out += ['本组函数：' + '、'.join(f'[{f.name}](#{f.name})' for f in g['members']) + '。', '']
        for f in g['members']:
            out += render_function(f, shown_sections)

    out += render_constants(h)

    out += [f'## {zh.LIBC_TITLE}', '', zh.LIBC_INTRO, '']
    rows = []
    for s in by_kind['libc']:
        proto, meaning = zh.LIBC.get(s['name'], ('', '标准 C'))
        rows.append([f"`{s['name']}`", f'`{proto}`' if proto else '—', meaning, s['since']])
    out += table(['函数', '原型', '说明', 'API'], rows)

    out += [f'## {zh.LIBGCC_TITLE}', '', zh.LIBGCC_INTRO, '']
    rows = [[f"`{s['name']}`", zh.LIBGCC.get(s['name'], '编译器辅助函数'), s['since']] for s in by_kind['libgcc']]
    out += table(['符号', '作用', 'API'], rows)
    while out and out[-1] == '':
        out.pop()
    return '\n'.join(out) + '\n'


# ---------------------------------------------------------------------------------------------


def compile_examples(cc, include, h, groups):
    jobs = []
    for g in groups:
        if g.get('example'):
            jobs.append((f"group {g['name']}", g['example'], g.get('example_scope') == 'file'))
    for f in h.funcs:
        d = zh.FUNCS.get(f.name)
        if d and d.get('example'):
            jobs.append((f.name, d['example'], d.get('example_scope') == 'file'))
    failures = []
    head = '#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n#include "bobo_app.h"\n'
    with tempfile.TemporaryDirectory() as tmp:
        for i, (where, code, file_scope) in enumerate(jobs):
            src = Path(tmp) / f'ex{i}.c'
            body = code if file_scope else f'int example(void) {{\n{code}\nreturn 0;\n}}\n'
            src.write_text(head + body, encoding='utf-8')
            r = subprocess.run([cc, '-fsyntax-only', '-std=gnu11', '-Wall', '-Wno-unused-variable',
                                '-Wno-unused-but-set-variable', '-Werror=implicit-function-declaration',
                                '-I', str(include), str(src)], capture_output=True, text=True, errors='replace')
            if r.returncode != 0:
                failures.append(f'{where}:\n{r.stderr.strip()}')
    return len(jobs), failures


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--root')
    ap.add_argument('--out')
    ap.add_argument('--cc')
    args = ap.parse_args()

    sdk = Path(__file__).resolve().parents[1]
    if args.root:
        root = Path(args.root).resolve()
        sdk = root / 'app-sdk' if (root / 'app-sdk' / 'include' / 'bobo_app.h').exists() else root
    header_path = sdk / 'include' / 'bobo_app.h'
    out_path = Path(args.out).resolve() if args.out else sdk / 'docs' / 'reference' / 'api.md'

    p = Problems()
    h = Header(header_path.read_text(encoding='utf-8'))
    sym = json.loads((sdk / 'host_symbols.json').read_text(encoding='utf-8'))
    _, exported = check(h, sym, p)
    check_zh(h, exported, p)
    groups = group_functions(h, p)
    text = render(h, sym, spec_builds(sdk / 'docs' / 'spec.md'), groups)
    for i, ln in enumerate(text.split('\n'), 1):
        if PRIVATE_RE.search(ln):
            p.error(f'api.md line {i} looks like a local path or an e-mail address: {ln.strip()[:80]}')
    if args.cc:
        n, failures = compile_examples(args.cc, sdk / 'include', h, groups)
        for f in failures:
            p.error('example does not compile: ' + f)
        print(f'compiled {n} examples with {args.cc}: {len(failures)} failed')

    for w in p.warnings:
        print('warning: ' + w, file=sys.stderr)
    for e in p.errors:
        print('error: ' + e, file=sys.stderr)
    n_funcs = len(h.funcs)
    summary = (f"API {sym['api']}: {len(sym['symbols'])} symbols, {n_funcs} bobo_* functions in "
               f"{len(groups)} groups; {len(p.errors)} errors, {len(p.warnings)} warnings")
    if args.check:
        current = out_path.read_text(encoding='utf-8').replace('\r\n', '\n') if out_path.exists() else None
        stale = current != text
        if stale:
            print(f'error: {out_path.name} is out of date: python app-sdk/tools/gen_api_docs.py', file=sys.stderr)
        print(summary)
        sys.exit(1 if p.errors or stale else 0)
    if p.errors:
        print(summary)
        sys.exit(f'not written: fix the errors above ({out_path.name})')
    crlf = out_path.exists() and b'\r\n' in out_path.read_bytes()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(text, encoding='utf-8', newline='\r\n' if crlf else '\n')
    print(summary)
    print(f'-> {out_path}')


if __name__ == '__main__':
    main()
