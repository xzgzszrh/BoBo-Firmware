#!/usr/bin/env python3
"""Host regression for the CJK-aware line breaking (BoBoOS 2.6): GfxRenderer::wrappedText's
lib/GfxRenderer/TextWrap.h against FreeInkUI's layoutText (freeink-sdk FreeInkUICore.h), which
measures the list rows wrappedText draws. Both compiled unchanged; fixed vectors, then every UI
string of lib/I18n/translations/*.yaml at 27 widths under two width models must wrap into the same
lines. Uses an existing C++20 compiler (g++ or clang++); nothing is installed.
"""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
VALUE = re.compile(r'^STR_[A-Z0-9_]+:\s*"((?:[^"\\]|\\.)*)"\s*$')


def corpus():
    out = []
    for yaml in sorted((ROOT / 'lib/I18n/translations').glob('*.yaml')):
        for line in yaml.read_text(encoding='utf-8').splitlines():
            m = VALUE.match(line)
            if not m or '\\n' in m.group(1):
                continue  # paragraphs with a designed break are split by their callers
            out.append(m.group(1).replace('\\"', '"').replace('\\\\', '\\'))
    return out


def main():
    cxx = next((shlex.split(c) for c in (os.environ.get('CXX'), 'g++', 'clang++') if c and shutil.which(shlex.split(c)[0])),
               None)
    if not cxx:
        raise SystemExit('C++20 compiler unavailable')
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        (work / 'corpus.txt').write_text('\n'.join(corpus()) + '\n', encoding='utf-8')
        binary = work / 'text_wrap'
        subprocess.run(cxx + ['-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                              '-I', str(ROOT / 'lib/GfxRenderer'), '-I', str(ROOT / 'lib/Utf8'),
                              '-I', str(ROOT / 'freeink-sdk/libs/ui/FreeInkUI/include'),
                              str(HERE / 'text_wrap_test.cpp'), str(ROOT / 'lib/Utf8/Utf8.cpp'), '-o', str(binary)],
                       check=True)
        subprocess.run([str(binary), str(work / 'corpus.txt')], check=True)


if __name__ == '__main__':
    main()
