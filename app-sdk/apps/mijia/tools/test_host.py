#!/usr/bin/env python3
"""Run cloud/spec/UI against synthetic hosts. Never uses accounts or devices.

Default sanitizer flags are mandatory; no network, compiler install or SDK edits.
Capability defines affect ONLY the host test stubs, never production code.
Utility differential/QR tests are a separate `python tools/test_util.py --cross`.
"""
import argparse
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
from test_util import find_compiler

APP = Path(__file__).resolve().parents[1]
OUT = APP / 'dist' / 'tests'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', help='native GCC/Clang; otherwise auto-detect, including WSL Ubuntu')
    args = parser.parse_args()
    cc = find_compiler(args.cc)
    OUT.mkdir(parents=True, exist_ok=True)
    flags = ['-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
             '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
             '-I' + cc.path(APP / '../../include'), '-I' + cc.path(APP / 'src')]
    json_sources = ['src/json.c', 'src/third_party/jsmn/jsmn.c']
    cases = [
        ('spec', 'tests/spec_test.c', json_sources, []),
        ('cloud-gate', 'tests/cloud_test.c', json_sources + ['src/util.c'], []),
        ('cloud-mock', 'tests/cloud_test.c', json_sources + ['src/util.c'],
         ['-DMJ_TEST_SAFE_CAPABILITIES=1']),
        ('ui', 'tests/ui_test.c', json_sources + ['src/util.c', 'src/third_party/qrcodegen/qrcodegen.c'], []),
    ]
    results = {'compiler': cc.info(), 'sanitizers': ['address', 'undefined'], 'cases': []}
    for name, source, dependencies, defines in cases:
        binary = OUT / (name + ('.exe' if not cc.distro and sys.platform == 'win32' else ''))
        cc.compile([*flags, *defines, *[APP / x for x in [source, *dependencies]], '-o', binary])
        output = cc.run([binary], timeout=180)
        log = OUT / ('ui-trace.jsonl' if name == 'ui' else name + '.txt')
        log.write_text(output, encoding='utf-8')
        results['cases'].append({'name': name, 'passed': True, 'output': str(log.relative_to(APP))})
        print(name + ': PASS (ASan / UBSan / leak detection)')
        if name != 'ui':
            print(output.rstrip())
    (OUT / 'host-results.json').write_text(json.dumps(results, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print('No real HTTP, OAuth, serial access or device control occurred.')


if __name__ == '__main__':
    main()
