"""Compile API-2 sources with stricter warnings and per-function stack reports.

This is an application-only check, not a firmware build. Output is under dist/.
All production paths are compiled; capabilities are checked at runtime.
"""
import importlib.util
import os
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True

APP = Path(__file__).resolve().parents[1]
SDK = APP.parents[1]


def main():
    spec = importlib.util.spec_from_file_location('sdk_build', SDK / 'build.py')
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)
    tmp = APP / 'dist' / 'stack' / 'tmp'
    tmp.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env.update(TMP=str(tmp), TEMP=str(tmp), TMPDIR=str(tmp))
    for target in ('s3', 's31'):
        out = APP / 'dist' / 'stack' / target / 'api2'
        out.mkdir(parents=True, exist_ok=True)
        for source in sorted((APP / 'src').rglob('*.c')):
            name = source.relative_to(APP / 'src').as_posix().replace('/', '_')
            dest = out / (name + '.o')
            cmd = [build.tool(target, 'gcc'), *build.CFLAGS, *build.TARGETS[target]['cflags'],
                   '-Wextra', '-Werror', '-Wframe-larger-than=1024', '-fstack-usage',
                   '-I' + str(SDK / 'include'), '-I' + str(APP / 'src'),
                   '-c', str(source), '-o', str(dest)]
            subprocess.run(cmd, check=True, env=env)
        entries = []
        for report in out.glob('*.su'):
            for line in report.read_text(encoding='utf-8').splitlines():
                parts = line.split('\t')
                if len(parts) >= 3:
                    assert int(parts[1]) <= 1024, line
                    assert parts[2] in ('static', 'dynamic,bounded'), line
                    entries.append((int(parts[1]), parts[0].rsplit(':', 1)[-1], parts[2]))
        assert entries, 'compiler produced no stack reports'
        entries.sort(reverse=True)
        for size, func, kind in entries[:8]:
            print(f'{target}/api2: {func}: {size} bytes ({kind})')
        print(f'{target}/api2: {len(entries)} function stack reports; strict compilation PASS')
    print('Static frame reports are NOT a measured runtime stack high-water mark.')


if __name__ == '__main__':
    main()
