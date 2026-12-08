"""Build the ink-* light apps (luaapps2): main.lua from src/ (tools/luabundle.py), app.json from catalog.json,
icon.png from icons.py; optionally store ZIPs through the SDK's pack.py (which runs tools/pkgcheck.py).

    python app-sdk/tools/ink-apps/build.py            # write main.lua / app.json / icon.png for every app
    python app-sdk/tools/ink-apps/build.py --check    # exit 1 when a generated file is stale
    python app-sdk/tools/ink-apps/build.py --pack DIR # also DIR/<id>-<version>.zip, store-checked
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
SDK = HERE.parent.parent
sys.path.insert(0, str(SDK / 'tools'))
sys.path.insert(0, str(HERE))
from luabundle import bundle  # noqa: E402
from icons import draw_icon  # noqa: E402

VERSION = '2.0.1'
CATALOG = json.loads((HERE / 'catalog.json').read_text(encoding='utf-8'))


def products(slug, meta):
    app = SDK / 'apps' / slug
    manifest = {'id': slug, 'name': meta['name'], 'name_zh_hant': meta['name_zh_hant'], 'name_en': meta['name_en'],
                'version': VERSION, 'api': 7, 'runtime': 'lua', 'entry': 'main.lua', 'type': 'light',
                'category': meta['category'], 'developer': 'BoBoOS', 'description': meta['description'],
                'permissions': meta.get('permissions', [])}
    main = bundle(app)
    assert len(main) <= 65536, f'{slug}: main.lua is {len(main)} bytes'
    return {'app.json': (json.dumps(manifest, indent=2, ensure_ascii=False) + '\n').encode(),
            'main.lua': main, 'icon.png': draw_icon(meta['icon'])}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--pack', type=Path, metavar='DIR')
    ap.add_argument('apps', nargs='*')
    a = ap.parse_args()
    stale = 0
    for slug, meta in CATALOG.items():
        if a.apps and slug not in a.apps:
            continue
        app = SDK / 'apps' / slug
        for name, data in products(slug, meta).items():
            p = app / name
            old = p.read_bytes() if p.exists() else None
            if old is not None and name != 'icon.png':  # text files may carry CRLF in a Windows checkout
                old = old.replace(b'\r\n', b'\n')
            if old != data:
                if a.check:
                    print(f'stale: {p}')
                    stale += 1
                else:
                    p.write_bytes(data)
        print(f'{slug}: main.lua {len((app / "main.lua").read_bytes())} B')
        if a.pack:
            subprocess.run([sys.executable, str(SDK / 'pack.py'), str(app), '--out', str(a.pack.resolve())], check=True)
    sys.exit(1 if stale else 0)


if __name__ == '__main__':
    main()
