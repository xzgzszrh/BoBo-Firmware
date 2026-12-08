#!/usr/bin/env python3
"""BoBo light-app (轻应用) simulator: see app-sdk/docs/SIMULATOR.md and app-sdk/ai/SCRIPT.md.

    python app-sdk/tools/luasim/luasim.py APP_DIR SCRIPT OUT_DIR [--board s3|plus|sf57|both|all]
                                          [--locale zh_CN|zh_TW|en] [--seed N] [--keep-data] [--native]
                                          [--system-font TTF | --no-system-font]

Runs SCRIPT against APP_DIR on the WebAssembly build of the simulator (app-sdk/tools/luasim-wasm/dist, Node >= 18:
the firmware's Lua runtime lib/BoboLua, its canvas src/apps/lua/LuaGfxCanvas and the production renderer and UI
font, the same module the BoBo cloud uses) and writes OUT_DIR/<board>/<shot>.png (portrait 480x800 or 684x1216,
1 bit), OUT_DIR/<board>/result.json (every step as JSON) and OUT_DIR/<board>/log.txt (the step log).
--native: use the native build instead (make -C app-sdk/tools/luasim native; g++ here or in WSL Ubuntu).
System font: like every shipped device, the simulator chains the SD-card system font (BoBo 宋体,
BoBoSerifSC-Regular.ttf) behind the UI font: $BOBO_SYSTEM_FONT, else the copy system_font.py installed next to the
WebAssembly module. --system-font picks another file; --no-system-font simulates a board without it (debugging only).
Exit 1 when the app failed (runtime error, budget, memory, syntax) or a script step could not run.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
CLI = HERE.parent / 'luasim-wasm/dist/cli.mjs'
TTF = ROOT / 'assets/fonts/BoBoSerifSC-Base.ttf'
sys.path.insert(0, str(HERE))
import system_font  # noqa: E402  (same directory)


def system_font_file(a):
    """The SD system font this run chains, or None (--no-system-font, or not installed: says so)."""
    if a.no_system_font:
        return None
    f = Path(a.system_font) if a.system_font else system_font.resolve()
    if a.system_font and not f.is_file():
        sys.exit(f'no such system font: {f}')
    if not f:
        print('luasim: the SD system font is not installed (app-sdk/tools/luasim/system_font.py install SRC | build); '
              'text the embedded base font lacks is blank here, not on devices', file=sys.stderr)
    return f


def log_text(result):
    lines = []
    for s in result['steps']:
        lines.append(f"> {s['cmd']}")
        lines += [f'  log: {l}' for l in s['logs']]
        for c in s['commits']:
            lines.append(f"  commit {c['mode']} " + ' '.join(f'[{r[0]},{r[1]} {r[2]}x{r[3]}]' for r in c['rects']))
        lines += [f'  {n}' for n in s['notes']]
        if s.get('error'):
            lines.append(f"  ERROR ({s['error']['kind']}): {s['error']['message']}")
    sm = result['summary']
    lines.append(f"done: {sm['commits']} commits ({sm['half']} half), {len(sm['errors']) + len(sm['scriptErrors'])} failure(s)")
    lines.append(f"stats: {json.dumps(sm['stats'])} peaks: {json.dumps(sm['peaks'])} layout: {json.dumps(sm['layout'], ensure_ascii=False)}")
    return '\n'.join(lines) + '\n'


def run_wasm(a, boards):
    node = shutil.which('node') or sys.exit('Node.js 18+ is needed (or --native)')
    args = [node, str(CLI), 'run', a.app, a.script, a.out, '--board', a.board, '--shots', 'named', '--locale', a.locale,
            '--seed', str(int(a.seed, 0))]
    sysfont = system_font_file(a)
    args += ['--system-font', str(sysfont)] if sysfont else ['--no-system-font']
    if a.keep_data:
        args.append('--data')
    else:
        for b in boards:
            shutil.rmtree(Path(a.out) / b / 'data', ignore_errors=True)
    p = subprocess.run(args)
    for b in boards:
        res = Path(a.out) / b / 'result.json'
        if res.exists():
            text = log_text(json.loads(res.read_text(encoding='utf-8')))
            (Path(a.out) / b / 'log.txt').write_text(text, encoding='utf-8')
            print(f'== {b}\n{text}', end='')
    return p.returncode


def run_native(a, boards):
    """The native build (make native): g++ here, or WSL Ubuntu's on Windows."""
    def wsl_path(p):
        p = str(Path(p).resolve()).replace('\\', '/')
        return '/mnt/' + p[0].lower() + p[2:]
    on_windows = os.name == 'nt'
    conv = wsl_path if on_windows else str
    prefix = ['wsl', '-d', 'Ubuntu', '--exec'] if on_windows else []
    subprocess.run(prefix + ['make', '-C', conv(HERE), 'native', '-j8'], check=True)
    manifest = json.loads((Path(a.app) / 'app.json').read_text(encoding='utf-8'))
    perms = [p if isinstance(p, str) else p.get('name', '') for p in manifest.get('permissions', [])]
    sysfont = system_font_file(a)
    rc = 0
    for b in boards:
        out = Path(a.out) / b
        out.mkdir(parents=True, exist_ok=True)
        data = out / 'data'
        if data.exists() and not a.keep_data:
            shutil.rmtree(data)
        data.mkdir(exist_ok=True)
        cmd = prefix + [conv(HERE / '.build/native/luasim'), '--board', b, '--app', conv(a.app), '--id', manifest['id'],
                        '--api', str(manifest.get('api', 7)), '--perm', ','.join(perms) or '-', '--script', conv(a.script), '--out', conv(out),
                        '--font', conv(TTF), '--system-font', conv(sysfont) if sysfont else 'none',
                        '--locale', a.locale, '--seed', a.seed, '--data', conv(data)]
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        text = p.stdout.decode('utf-8', 'replace')
        (out / 'log.txt').write_text(text, encoding='utf-8')
        print(f'== {b}\n{text}', end='')
        rc = rc or p.returncode
    return rc


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('app')
    ap.add_argument('script')
    ap.add_argument('out')
    ap.add_argument('--board', choices=('s3', 'plus', 'sf57', 'both', 'all'), default='both')
    ap.add_argument('--locale', default='zh_CN')
    ap.add_argument('--seed', default='0x5EED2026')
    ap.add_argument('--keep-data', action='store_true', help='reuse OUT/<board>/data from an earlier run')
    ap.add_argument('--native', action='store_true')
    ap.add_argument('--system-font', help='the SD system font file (default: $BOBO_SYSTEM_FONT or the installed copy)')
    ap.add_argument('--no-system-font', action='store_true', help='simulate a board without the SD system font (debugging)')
    a = ap.parse_args()
    boards = {'both': ('s3', 'plus'), 'all': ('s3', 'plus', 'sf57')}.get(a.board, (a.board,))
    sys.exit(run_native(a, boards) if a.native else run_wasm(a, boards))


if __name__ == '__main__':
    main()
