"""Light-app (Lua) commands of the bobo CLI: new --lua, check, sim, bundle, pack, preview.

All Lua work goes through the WebAssembly module in tools/luasim-wasm/dist (Node >= 18): the same checker and
simulator the BoBo cloud runs, built from the firmware's own Lua runtime, canvas, renderer and font.

App layouts (both work everywhere):
  flat   app.json + main.lua [+ module.lua ...] [+ bundle.json]   kit.lua is added when the code uses `kit`;
         the bundled main.lua goes to dist/main.lua (your main.lua stays the source)
  src/   app.json + src/*.lua + src/bundle.json                   the bundle is written to ./main.lua
A main.lua that starts with "-- main.lua: generated" / "bundled" is already a bundle and is used as it is.
"""
import http.server
import json
import shutil
import socketserver
import subprocess
import sys
import threading
import webbrowser
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
SDK = TOOLS.parent
DIST = TOOLS / 'luasim-wasm/dist'
CLI = DIST / 'cli.mjs'


def is_lua(manifest):
    return manifest.get('runtime') == 'lua'


def node(*args, capture=False):
    if not CLI.is_file() or not (DIST / 'luasim-core.wasm').is_file():
        sys.exit('Build the optional simulator first: make -C app-sdk/tools/luasim dist (Emscripten).')
    exe = shutil.which('node')
    if not exe:
        sys.exit('Lua tools need Node.js 18 or newer on PATH (https://nodejs.org)')
    return subprocess.run([exe, str(CLI), *map(str, args)], capture_output=capture, text=capture,
                          encoding='utf-8' if capture else None)


def _prebundled(main):
    return main.exists() and main.read_text(encoding='utf-8', errors='replace').startswith(
        ('-- main.lua: generated', '-- main.lua: bundled'))


def bundle(app):
    """The main.lua the device runs: path of the bundle (written when needed)."""
    app = Path(app)
    if (app / 'src').is_dir():
        out = app / 'main.lua'
    elif _prebundled(app / 'main.lua'):
        return app / 'main.lua'
    else:
        out = app / 'dist/main.lua'
        out.parent.mkdir(parents=True, exist_ok=True)
    r = node('bundle', app, '--out', out)
    if r.returncode:
        sys.exit(r.returncode)
    return out


def stage(app):
    """dist/stage/: what the package contains (app.json, the bundled main.lua, icon.png)."""
    app = Path(app)
    main = bundle(app)
    dest = app / 'dist/stage'
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    shutil.copyfile(app / 'app.json', dest / 'app.json')
    shutil.copyfile(main, dest / 'main.lua')
    if (app / 'icon.png').exists():
        shutil.copyfile(app / 'icon.png', dest / 'icon.png')
    return dest


def check(app):
    r = node('check', app, '--json', capture=True)
    try:
        return json.loads(r.stdout)
    except ValueError:
        sys.exit(r.stderr or r.stdout or 'the Lua checker did not answer')


def print_check(report):
    for i in report['issues']:
        where = f"{i.get('file') or 'main.lua'}:{i.get('line') or '-'}"
        print(f"  {i['level'].upper():7} {i['code']} {where} {i['message']}")
        if i.get('hint'):
            print(f"          -> {i['hint']}")
    s = report.get('summary') or {}
    print(f"Lua check: {'OK' if report['ok'] else 'REJECTED'}  {s.get('size', 0)} bytes, {s.get('lines', 0)} lines, "
          f"permissions used: {', '.join(s.get('uses') or []) or 'none'}")


def default_script(app):
    for p in (Path(app) / 'play.txt', Path(app) / 'sim/play.txt'):
        if p.exists():
            return p
    return None


def sim(app, script=None, out=None, board='both', shots='named'):
    app = Path(app)
    script = Path(script) if script else default_script(app)
    if not script:
        script = app / 'dist/empty-script.txt'
        script.parent.mkdir(parents=True, exist_ok=True)
        script.write_text('shot start\n', encoding='utf-8')
    out = Path(out) if out else app / 'dist/sim'
    return node('run', app, script, out, '--board', board, '--shots', shots).returncode


TEMPLATE_MAIN = '''-- {name}: a light app (Lua, API 7) on kit.lua, the SDK's component library (app-sdk/ai/kit.md).
-- Edit, then: bobo check / bobo sim / bobo preview / bobo pack. Design rules: app-sdk/ai/system.md.
local K = kit
local c, px = K.c, K.px

local st = {{count = 0}}               -- all state in one table, saved on stop()
local Main = {{title = "{name}"}}

local function changed()
  K.save("st", st)
  K.render()
end

Main.tools = {{{{text = "说明", on = function() K.go(K.help("说明", {{"点「加一」计数。", K.KEYS}})) end}}}}
Main.draw = function()
  local y = K.top + px(60)
  K.label(K.cx, y, K.cw, K.lh.digits_large + px(20), tostring(st.count), "digits_large")
  K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {{
    {{id = "reset", text = "清零", dim = st.count == 0, on = function() st.count = 0 changed() end}},
    {{id = "plus", text = "加一", primary = true, on = function() st.count = st.count + 1 changed() end}},
  }})
end

return {{
  start = function()
    st = K.load("st") or st
    K.open({{Main}})
  end,
  event = function(e) K.event(e) end,
  stop = function() K.save("st", st) end,
}}
'''

TEMPLATE_PLAY = '''# Simulator script (app-sdk/ai/SCRIPT.md): bobo sim
shot 01-start
tap_id plus
tap_id plus
shot 02-two
tap_id kt 1
shot 03-help
tap_id kb
restart
shot 04-restored
key down
key down long
shot 05-keys
'''


def new_app(dest, app_id, name, write_icon):
    dest.mkdir(parents=True)
    manifest = {'id': app_id, 'name': name, 'name_en': app_id, 'version': '0.1.0', 'api': 7, 'runtime': 'lua',
                'entry': 'main.lua', 'type': 'light', 'category': 'tools', 'description': '一句话说明这个应用做什么',
                'permissions': []}
    (dest / 'app.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    (dest / 'main.lua').write_text(TEMPLATE_MAIN.format(name=name), encoding='utf-8')
    (dest / 'play.txt').write_text(TEMPLATE_PLAY, encoding='utf-8')
    (dest / '.gitignore').write_text('dist/\n', encoding='utf-8')
    (dest / 'README.md').write_text(
        f'# {name}\n\n轻应用（Lua，API 7）。设计与平台规则：SDK 的 docs/lua-apps.md；组件：ai/kit.md；接口：ai/lua-api.md。\n\n'
        '```\nbobo check      # 检查（与商店、云端同一个检查器）\nbobo sim        # 在两种屏幕上跑 play.txt，截图在 dist/sim/\n'
        'bobo preview    # 浏览器里交互预览\nbobo pack       # dist/<id>-<version>.zip\n```\n', encoding='utf-8')
    write_icon(dest / 'icon.png')


def preview(app, port=8765):
    """Serves the WebAssembly preview page with this app (localhost only) and opens the browser."""
    app = Path(app).resolve()
    main = bundle(app)
    root = app / 'dist/preview'
    if root.exists():
        shutil.rmtree(root)
    shutil.copytree(DIST, root)
    shutil.copyfile(main, root / 'app-main.lua')
    shutil.copyfile(app / 'app.json', root / 'app-app.json')

    class Quiet(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *a, **k):
            super().__init__(*a, directory=str(root), **k)

        def log_message(self, *a):
            pass

    Quiet.extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, '.mjs': 'text/javascript',
                            '.wasm': 'application/wasm'}
    with socketserver.TCPServer(('127.0.0.1', port), Quiet) as httpd:
        url = f'http://127.0.0.1:{port}/preview.html?src=app-main.lua&manifest=app-app.json'
        print(f'preview: {url}  (Ctrl+C to stop; rebuild with bobo preview after editing)')
        threading.Timer(0.5, lambda: webbrowser.open(url)).start()
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            pass
