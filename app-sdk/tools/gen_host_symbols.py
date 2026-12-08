"""Generate app-sdk/host_symbols.json from the firmware's ELF export table.

usage: python app-sdk/tools/gen_host_symbols.py [--check]

Reads kSymbols in src/apps/ElfHostApi.cpp (SYM(name, level) and {"name", addr, level} entries)
and kApiLevel in src/apps/AppRegistry.h, and writes
    {"api": N, "symbols": [{"name": ..., "since": level, "kind": "bobo|libc|libgcc"}, ...]}
in table order. build.py builds the link stub from this file, elfcheck.py checks imports against
it, and docs/reference/api.md is generated from it (gen_api_docs.py). Run it after changing the
export table; --check exits 1 when the file is out of date (for CI).
"""
import json
import re
import sys
from pathlib import Path

SDK = Path(__file__).resolve().parents[1]
REPO = SDK.parent
SOURCE = REPO / 'src' / 'apps' / 'ElfHostApi.cpp'
REGISTRY = REPO / 'src' / 'apps' / 'AppRegistry.h'
OUT = SDK / 'host_symbols.json'
ENTRY = re.compile(r'SYM\((\w+),\s*(\d+)\)|\{"(\w+)",[^{}]*?,\s*(\d+)\}')


def kind(name):
    if name.startswith('bobo_'):
        return 'bobo'
    if name.startswith('__'):
        return 'libgcc'
    return 'libc'


def generate():
    text = SOURCE.read_text(encoding='utf-8')
    table = text[text.index('const Symbol kSymbols[]'):]
    table = table[:table.index('};')]
    symbols = []
    for m in ENTRY.finditer(table):
        name, since = (m.group(1), m.group(2)) if m.group(1) else (m.group(3), m.group(4))
        symbols.append({'name': name, 'since': int(since), 'kind': kind(name)})
    api = int(re.search(r'kApiLevel\s*=\s*(\d+)', REGISTRY.read_text(encoding='utf-8')).group(1))
    top = max(s['since'] for s in symbols)
    if top > api:
        sys.exit(f'{SOURCE.name}: a symbol has level {top} but kApiLevel is {api}')
    names = [s['name'] for s in symbols]
    if len(set(names)) != len(names):
        sys.exit('duplicate names in kSymbols')
    return {'api': api, 'source': 'src/apps/ElfHostApi.cpp kSymbols (app-sdk/tools/gen_host_symbols.py)',
            'symbols': symbols}


def render(data):
    lines = ['{', f'  "api": {data["api"]},', f'  "source": {json.dumps(data["source"])},', '  "symbols": [']
    rows = [f'    {json.dumps(s)}' for s in data['symbols']]
    lines.append(',\n'.join(rows))
    lines += ['  ]', '}', '']
    return '\n'.join(lines)


def main():
    text = render(generate())
    if '--check' in sys.argv:
        current = OUT.read_text(encoding='utf-8') if OUT.exists() else ''
        if current.replace('\r\n', '\n') != text:
            sys.exit(f'{OUT} is out of date: run python app-sdk/tools/gen_host_symbols.py')
        print('host_symbols.json is up to date')
        return
    OUT.write_text(text, encoding='utf-8', newline='\r\n')
    print(f'-> {OUT} ({text.count(chr(34) + "name" + chr(34))} symbols)')


if __name__ == '__main__':
    main()
