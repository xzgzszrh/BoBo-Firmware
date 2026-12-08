"""Host check of the EINK-4-Plus page-turn DU table against the real my_waveform.c.

Uses native gcc/clang, or WSL Ubuntu's gcc from Windows (like the other suites).
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SRC = ROOT / 'freeink-sdk/libs/display/EpdiyS31/src'


def to_wsl(path):
    p = str(Path(path).resolve()).replace('\\', '/')
    return f'/mnt/{p[0].lower()}{p[2:]}' if len(p) > 1 and p[1] == ':' else p


def toolchain():
    for name in (os.environ.get('CC'), 'gcc', 'clang'):
        if name and shutil.which(name):
            return [name], lambda p: str(p)
    if os.name == 'nt' and shutil.which('wsl'):
        return ['wsl', '-e', 'gcc'], to_wsl
    raise SystemExit('C compiler unavailable; use native gcc/clang or WSL Ubuntu')


def main():
    cc, path = toolchain()
    with tempfile.TemporaryDirectory(prefix='epdiy-settle-', dir=HERE) as tmp:
        exe = Path(tmp) / 'check_settle'
        cmd = cc + ['-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-I', path(HERE / 'stubs'), '-I', path(SRC),
                    path(HERE / 'check_settle.c'), path(SRC / 'waveforms/my_waveform.c'), '-o', path(exe)]
        subprocess.run(cmd, check=True)
        run = (['wsl', '-e', path(exe)] if cc[0] == 'wsl' else [str(exe)])
        return subprocess.run(run).returncode


if __name__ == '__main__':
    sys.exit(main())
