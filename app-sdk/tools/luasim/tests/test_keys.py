"""Exercise the actual app.json -> luasim -> Lua runtime path on two panel sizes.

Usage: python app-sdk/tools/luasim/tests/test_keys.py OUTPUT_DIR
Input profiles change only the loan policy; they do not emulate board hardware.
"""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent


def main(out):
    source = (HERE / 'keys.lua').read_text(encoding='utf-8')
    out.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=out) as temp:
        app = Path(temp)
        for api, profile, permitted in ((7, 'metalio', True), (7, 'e39p1', True), (8, 'metalio', True),
                                        (8, 'gyd7n6', True), (8, 'e39p1', True), (8, 'y1', True), (8, 'metalio', False)):
            case = f"api{api}-{profile}-{'granted' if permitted else 'denied'}"
            manifest = dict(id='keys-test', runtime='lua', api=api, permissions=['buttons'] if permitted else [])
            (app / 'app.json').write_text(json.dumps(manifest), encoding='utf-8')
            (app / 'main.lua').write_text(f'local api, profile, permitted = {api}, "{profile}", {str(permitted).lower()}\n' + source,
                                          encoding='utf-8')
            subprocess.run([sys.executable, HERE.parent / 'luasim.py', app, HERE / 'keys.txt', out / case,
                            '--key-profile', profile], check=True)
            for board in ('s3', 'plus'):
                log = (out / case / board / 'log.txt').read_text(encoding='utf-8')
                if log.count('PASS logical key contract') != 1:
                    raise SystemExit(f'{case}/{board}: missing completion marker')
            print(f'{case}: PASS on s3 + plus', flush=True)


if __name__ == '__main__':
    main(Path(sys.argv[1]).resolve())
