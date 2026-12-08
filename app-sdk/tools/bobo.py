"""bobo: build, run and debug BoBo apps on a device over USB (the dev protocol).

usage: bobo [--port COMx] [--json] <command> [args]      (bobo = python <SDK>/tools/bobo.py; the SDK
       folder has bobo.cmd / bobo wrappers: put it on PATH)

  doctor                      check toolchains, Python modules and the device; says how to fix
  new <id> [--ui|--lua] [--dir D]   a new app from a template (D/<id>/): ELF (C), --ui (ui.json, no code)
                              or --lua (a light app: main.lua on kit.lua, runs on every board)
  build [app] [--target T|--all]   compile (default: both targets) -> app/dist/<target>/<id>/
  check [app|app.elf|pkg.zip] the store's upload check on the packed app (same issue codes as the
                              website) plus the device's ELF checks.
                              Light apps: also the Lua checker (syntax by the device's Lua 5.5, bobo.*
                              names / arguments, permissions, sandbox, globals, budgets, glyphs)
  sim [app] [script] [--board s3|plus|sf57|both|all] [--out D] [--shots none|named|changed|every]
                              light apps: run a script (default play.txt) on the simulator, PNGs in D
  bundle [app]                light apps: the single main.lua the device runs (kit.lua included)
  preview [app] [--port P]    light apps: interactive preview in the browser (localhost)
  pack [app]                  the store zip (app/dist/<id>-<version>.zip), checked
  import [app|zip] [--sd D:|--to HOST]   local install without the store: copy the zip to the TF
                              card's /apps-import/ or upload it to the device's web page, then
                              install it on the device (应用商店 › 导入)
  push [app] [--run]          build for the connected board, upload, install (keeps state.json, user/)
  run <id> | stop [id]        open an app / stop the ELF app in front (no reboot)
  apps | uninstall <id>       installed apps / remove one
  logs [--json] [--app id] [--raw] [--seconds S]   stream bobo_log messages and app start/exit
  shot [-o screen.png]        screenshot (PNG, what the user sees)
  tap X Y [--long] | swipe left|right|up|down | key NAME | text "..." [--submit]
  info | state                sys.info / ui.state (screen stack, app in front)
  ls PATH | get PATH -o FILE | rm PATH [-r]   files under apps/<id>/ and dev/ (Developer Mode)
  crash [--symbolize] [--app DIR] [--elf F] [--clear]   last crash; --symbolize maps it to file:line
  call CMD [JSON]             any dev protocol command (sys.commands lists them)
  cmd "LINE" [--wait S] [--grep T]   an old CMD: text command; prints the device log for S seconds

The board is found by asking every USB serial port for sys.info (no fixed serial number);
--port or BOBO_PORT picks one. Opening the port never resets the board. --json prints the
protocol's data as JSON (for scripts and AI agents). Needs pyserial (python -m pip install pyserial);
building needs the Espressif toolchains (doctor). Rules: docs/spec.md; protocol: docs/protocol.md.
"""
import argparse
import hashlib
import json
import os
import queue
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import uuid
import zlib
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
SDK = TOOLS.parent
sys.path[:0] = [str(SDK), str(TOOLS)]
if hasattr(sys.stdout, 'reconfigure'):
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')  # GBK consoles
    sys.stderr.reconfigure(encoding='utf-8', errors='replace')

ID_RE = re.compile(r'^[a-z0-9][a-z0-9-]{1,38}[a-z0-9]$')
IMPORT_DIR = 'apps-import'                        # firmware sdpaths::kAppImportDir
ESPRESSIF_VID = 0x303A
JSON_OUT = False


class DeviceError(Exception):
    def __init__(self, code, msg, frame=None):
        super().__init__(f'{code}: {msg}')
        self.code, self.msg, self.frame = code, msg, frame or {}


def die(msg, code=1):
    print(msg, file=sys.stderr)
    sys.exit(code)


def out(data, text=None):
    """Prints a result: JSON with --json, else the text (or JSON when no text is given)."""
    if JSON_OUT or text is None:
        print(json.dumps(data, ensure_ascii=False, indent=1))
    else:
        print(text)


def hint(e):
    fixes = {
        'dev_mode_off': 'On the device: 设置 > 系统 > 开发者模式 (Settings > System > Developer mode), then try again.',
        'not_installed': 'bobo.py apps lists the installed apps; bobo.py push installs one.',
        'needs_api': 'The firmware is older than the app: update the device firmware or lower app.json "api".',
        'wrong_target': 'Build for the connected board: bobo.py push picks the target from sys.info.',
        'load_failed': 'bobo.py logs (or the serial log) shows why; app-sdk/docs/errors.md lists the fixes.',
    }
    return fixes.get(e.code, '')


# --- Transport -----------------------------------------------------------------------------------

class Device:
    """One serial connection: a reader thread splits device lines into protocol frames
    (BOBO:{...} anywhere in a line), chunk events and plain log text."""

    def __init__(self, port):
        try:
            import serial
        except ImportError:
            die('pyserial is missing: python -m pip install pyserial')
        self.port = port
        s = serial.Serial()
        s.port, s.baudrate, s.timeout, s.write_timeout = port, 115200, 0.05, 5
        s.dtr = s.rts = False  # opening must not reset the board
        s.open()
        self.ser = s
        self.lock = threading.Condition()
        self.replies, self.chunks = {}, {}
        self.events = queue.Queue(maxsize=20000)
        self.text = queue.Queue(maxsize=20000)
        self.next_id = int(time.time()) % 100000 * 10
        self.last_sent = 0.0
        self.alive = True
        threading.Thread(target=self._reader, daemon=True).start()

    def close(self):
        self.alive = False
        try:
            self.ser.close()
        except Exception:
            pass

    def _put(self, q, item):
        try:
            q.put_nowait(item)
        except queue.Full:
            pass

    def _reader(self):
        buf = b''
        while self.alive:
            try:
                data = self.ser.read(65536)
            except Exception:
                break
            if not data:
                continue
            buf += data
            while b'\n' in buf:
                raw, buf = buf.split(b'\n', 1)
                line = raw.decode('utf-8', 'replace').rstrip('\r')
                at = line.find('BOBO:{')
                if at < 0:
                    self._put(self.text, line)
                    continue
                if at > 0:
                    self._put(self.text, line[:at])
                try:
                    frame = json.loads(line[at + 5:])
                except ValueError:
                    continue  # a frame cut short: the request is retried
                if 'ev' in frame:
                    if frame['ev'] == 'chunk':
                        with self.lock:
                            self.chunks.setdefault(frame.get('id'), {})[frame.get('seq')] = frame
                    else:
                        self._put(self.events, frame)
                elif 'id' in frame:
                    with self.lock:
                        self.replies[frame['id']] = frame
                        self.lock.notify_all()

    def _send_line(self, line):
        data = line.encode('ascii')
        # The device queues 256 bytes of USB input: send long lines in slices it can keep up with.
        for i in range(0, len(data), 128):
            self.ser.write(data[i:i + 128])
            if len(data) > 128:
                time.sleep(0.002)
        self.last_sent = time.time()

    def call(self, cmd, args=None, timeout=6.0, retries=2):
        """Sends one request and returns its data; raises DeviceError for an error reply."""
        if time.time() - self.last_sent > 6 and len(json.dumps(args or {})) > 150:
            self.call('sys.info', timeout=3)  # wakes the device's whole-line reading (devproto::hostActive)
        for attempt in range(retries + 1):
            self.next_id += 1
            rid = self.next_id
            line = 'BOBO:' + json.dumps({'id': rid, 'cmd': cmd, 'args': args or {}}, separators=(',', ':')) + '\n'
            self._send_line(line)
            end = time.time() + timeout
            with self.lock:
                while rid not in self.replies and time.time() < end:
                    self.lock.wait(0.1)
                frame = self.replies.pop(rid, None)
            if frame is None:
                if attempt < retries:
                    continue
                raise DeviceError('timeout', f'no answer to {cmd} on {self.port} within {timeout:.0f} s')
            if frame.get('ok'):
                self._last_frame = frame
                return frame.get('data')
            err = frame.get('error') or {}
            raise DeviceError(err.get('code', 'error'), err.get('msg', ''), frame)
        raise AssertionError

    def take_chunks(self, rid):
        with self.lock:
            return self.chunks.pop(rid, {})

    def blob(self, cmd, args, timeout=30.0):
        """A command answered by chunk events plus a final reply with size and sha256."""
        data = self.call(cmd, args, timeout=timeout, retries=0)
        rid = self._last_frame['id']
        time.sleep(0.05)
        chunks = self.take_chunks(rid)
        parts = []
        for seq in range(data['chunks']):
            frame = chunks.get(seq)
            for _ in range(3):
                if frame and zlib.crc32(_b64(frame['data'])) == int(frame['crc32'], 16):
                    break
                frame = self.call('blob.get', {'seq': seq}, timeout=8)  # missing or damaged: ask again
            else:
                raise DeviceError('chunk_failed', f'chunk {seq} kept arriving damaged')
            parts.append(_b64(frame['data']))
        blob = b''.join(parts)
        if len(blob) != data['size'] or hashlib.sha256(blob).hexdigest() != data['sha256']:
            raise DeviceError('sha256_mismatch', 'the transfer does not match the device sha256')
        return data, blob


def _b64(text):
    import base64
    return base64.b64decode(text)


def usb_ports():
    try:
        from serial.tools import list_ports
    except ImportError:
        die('pyserial is missing: python -m pip install pyserial')
    ports = [p for p in list_ports.comports() if p.vid]
    ports.sort(key=lambda p: (p.vid != ESPRESSIF_VID, p.device))
    return ports


def connect(args):
    """Opens the board: --port / BOBO_PORT, else the one USB serial port that answers sys.info."""
    if args.port:
        dev = Device(args.port)
        try:
            return dev, dev.call('sys.info', timeout=3)
        except DeviceError as e:
            dev.close()
            die(f'{args.port}: {e}. Is the device awake (press the power key) and running a firmware '
                'with the dev protocol (protocol 1, API 6+)?')
    found, notes = [], []
    for p in usb_ports():
        try:
            dev = Device(p.device)
        except Exception as e:  # busy: another program (or agent) holds it
            notes.append(f'{p.device}: cannot open ({e.__class__.__name__})')
            continue
        try:
            found.append((dev, dev.call('sys.info', timeout=2, retries=1)))
        except DeviceError:
            notes.append(f'{p.device}: no dev-protocol answer')
            dev.close()
    if len(found) == 1:
        return found[0]
    for dev, _ in found:
        dev.close()
    if found:
        die('several BoBo devices answer; pick one with --port:\n' + '\n'.join(
            f"  {d.port}: {i['board']} ({i['target']}) {i.get('hardware_id', '')}" for d, i in found))
    die('no BoBo device found. ' + ('; '.join(notes) if notes else 'No USB serial ports.') +
        '\nWake the device (power key), connect USB data (not a charge-only cable), close serial monitors, '
        'or pass --port.')


# --- Commands: SDK (no device) -----------------------------------------------------------------

def app_dir(path):
    p = Path(path or '.').resolve()
    if not (p / 'app.json').exists():
        die(f'{p} has no app.json (pass the app folder)')
    return p


def manifest_of(app):
    return json.loads((app / 'app.json').read_text(encoding='utf-8'))


def cmd_doctor(args):
    import build
    ok = True
    print(f'python {sys.version.split()[0]} ({sys.executable})')
    try:
        import serial
        print(f'  pyserial {serial.__version__}: ok')
    except ImportError:
        # Only the USB commands need it: TF card and web import (bobo import) work without.
        ok = ok and args.no_device
        print('  pyserial: MISSING -> python -m pip install pyserial (USB commands: push, logs, shot, crash...)')
    try:
        import PIL
        print(f'  Pillow {PIL.__version__}: ok (icons)')
    except ImportError:
        print('  Pillow: not installed (optional: icons use a built-in PNG reader) -> python -m pip install pillow')
    for target, t in build.TARGETS.items():
        d = build.find_toolchain(target)
        if not d:
            ok = False
            print(f"  {target}: {t['prefix']}gcc NOT FOUND. Install Espressif's GCC for "
                  f"{'ESP32-S3 (xtensa-esp-elf)' if target == 's3' else 'ESP32-S31 (riscv32-esp-elf, GCC 15+)'}:"
                  f" the ESP-IDF tools installer, or PlatformIO with the pioarduino platform; then put its bin "
                  f"folder on PATH or set {t['env']}. Searched: " + ', '.join(str(p) for p in build.toolchain_dirs(target)))
            continue
        gcc = d / f"{t['prefix']}gcc{build.EXE}"
        version = subprocess.run([str(gcc), '--version'], capture_output=True, text=True).stdout.splitlines()[0]
        lib = subprocess.run([str(gcc), *t['cflags'], '-print-libgcc-file-name'], capture_output=True,
                             text=True).stdout.strip()
        good = Path(lib).exists()
        ok &= good
        print(f'  {target}: {version} in {d}' + ('' if good else f' -- no libgcc for {t["cflags"]}: wrong toolchain'))
    table = SDK / 'host_symbols.json'
    host = json.loads(table.read_text(encoding='utf-8'))
    print(f"  host_symbols.json: API {host['api']}, {len(host['symbols'])} symbols")
    if (SDK.parent / 'src' / 'apps' / 'ElfHostApi.cpp').exists():
        r = subprocess.run([sys.executable, str(TOOLS / 'gen_host_symbols.py'), '--check'], capture_output=True,
                           text=True)
        print('  ' + (r.stdout or r.stderr).strip())
        ok &= r.returncode == 0
    if not args.no_device:
        try:
            dev, info = connect(args)
            dev.close()
            print(f"  device: {info['board']} ({info['target']}) on {dev.port}, firmware {info['version']} "
                  f"build {info['build']}, API {info['api']}, Developer Mode "
                  f"{'on' if info['dev_mode'] else 'OFF (settings > system)'}")
            if info['api'] < host['api']:
                print(f"  note: the device has API {info['api']}, this SDK {host['api']}: apps needing newer "
                      'levels will not install')
        except SystemExit as e:
            print(f'  device: {e}')
    print('OK' if ok else 'PROBLEMS above')
    sys.exit(0 if ok else 1)


TEMPLATE_MAIN = r'''/* {name}: a BoBo ELF app. Run it: bobo push {id} --run   (rules: <SDK>/docs/spec.md) */
#include <stdio.h>
#include <string.h>

#include "bobo_app.h"

/* Sizes are designed for the 3.97" screen and scaled on the 4.7" Plus. */
static int px(int n) {{ return bobo_screen_width() > 600 ? n * 5 / 4 : n; }}

typedef struct {{
  int x, y, w, h;
}} rect_t;

static int taps;
static rect_t button;

static bool hit(rect_t r, int x, int y) {{ return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }}

static void draw(int refresh) {{
  const int w = bobo_screen_width();
  char line[64];
  bobo_clear();
  int y = bobo_draw_header("{name}") + px(24);
  snprintf(line, sizeof(line), "点了 %d 次", taps);
  bobo_draw_text(BOBO_FONT_BODY, px(24), y, line, true, false);
  button = (rect_t){{px(24), y + px(48), w - px(48), px(56)}};
  bobo_fill_round_rect(button.x, button.y, button.w, button.h, px(10), true);
  bobo_draw_text(BOBO_FONT_BODY, button.x + px(16), button.y + px(14), "点一下", false, true);
  bobo_refresh(refresh);
}}

int app_main(int argc, char* argv[]) {{
  (void)argc;
  bobo_log("started, folder %s", argv[1]);
  draw(BOBO_REFRESH_HALF); /* the first screen: HALF clears what was there */
  for (;;) {{
    bobo_event_t ev;
    if (!bobo_wait_event(&ev, 60000)) continue;
    switch (ev.type) {{
      case BOBO_EV_EXIT:
        return 0;
      case BOBO_EV_REDRAW:
        draw(BOBO_REFRESH_HALF);
        break;
      case BOBO_EV_BUTTON:
        if (ev.button == BOBO_BTN_BACK) return 0;
        break;
      case BOBO_EV_TAP:
        if (hit(button, ev.x, ev.y)) {{
          ++taps;
          bobo_log("tap %d", taps);
          draw(BOBO_REFRESH_FAST);
        }}
        break;
    }}
  }}
}}
'''


# A ui.json app that runs before it is published: it calls only BoBo's built-in read-only tools
# (bobo.weather_get, bobo.places_list), which need no mcp.json and no connection on the website.
TEMPLATE_UI = {
    'schema': 1, 'home': 'home',
    'screens': {
        'home': {'kind': 'menu', 'title': '{name}',
                 'items': [{'label': '天气', 'subtitle': '我的城市', 'open': 'weather'},
                           {'label': '我的地址', 'subtitle': 'BoBo 网站「我的地址」', 'open': 'places'},
                           {'label': '原始数据', 'open': 'raw'}]},
        'weather': {'kind': 'json', 'title': '天气', 'load': {'tool': 'bobo.weather_get', 'cache': 600},
                    'empty': '还没有城市：在 BoBo 网站添加'},
        'places': {'kind': 'list', 'title': '我的地址', 'load': {'tool': 'bobo.places_list', 'cache': 300},
                   'items': 'places',
                   'row': {'title': '{{item.label}}', 'subtitle': '{{item.address}}', 'value': '{{item.kindLabel}}'},
                   'empty': '还没有地址：在 BoBo 网站「我的地址」添加'},
        'raw': {'kind': 'json', 'title': '原始数据', 'load': {'tool': 'bobo.places_list'}},
    },
}


def write_icon_png(path, size=64):
    """A placeholder launcher icon (a black ring on white), standard library only."""
    rows = []
    c, r_out, r_in = (size - 1) / 2, size * 0.42, size * 0.30
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            d = ((x - c) ** 2 + (y - c) ** 2) ** 0.5
            row.append(0 if r_in <= d <= r_out else 255)
        rows.append(bytes(row))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 0, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b''))


def cmd_new(args):
    if not ID_RE.match(args.id):
        die('id: 3-40 characters, a-z 0-9 and -, not starting or ending with - (it is the store slug)')
    dest = Path(args.dir or '.').resolve() / args.id
    if dest.exists():
        die(f'{dest} exists')
    name = args.name or args.id
    if getattr(args, 'lua', False):
        import luatool
        luatool.new_app(dest, args.id, name, write_icon_png)
        out({'created': str(dest), 'kind': 'lua'},
            f'-> {dest} (light app, Lua)\n   next: cd {dest} && bobo check && bobo sim && bobo preview   '
            '(rules: SDK ai/system.md, components: ai/kit.md)')
        return
    dest.mkdir(parents=True)
    # api: the lowest level the code needs (spec §4), so the app reaches the most devices; build.py
    # says when a new call needs a higher one.
    manifest = {'id': args.id, 'name': name, 'name_en': args.id, 'version': '0.1.0', 'api': 1,
                'description': '一句话说明这个应用做什么', 'category': 'tools'}
    if args.ui:
        manifest.update({'ui': 'ui.json', 'min_firmware_build': 193})
        ui = json.loads(json.dumps(TEMPLATE_UI).replace('{name}', name))
        (dest / 'ui.json').write_text(json.dumps(ui, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    else:
        manifest['elf'] = 'app.elf'
        (dest / 'src').mkdir()
        (dest / 'src' / 'main.c').write_text(TEMPLATE_MAIN.format(name=name, id=args.id), encoding='utf-8')
    (dest / 'app.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    write_icon_png(dest / 'icon.png')
    (dest / '.gitignore').write_text('dist/\n', encoding='utf-8')
    loop = ('bobo push . --run       # USB, Developer Mode\nbobo logs\n' if not args.ui else
            'bobo push . --run       # USB, Developer Mode (ui.json apps too)\n')
    (dest / 'README.md').write_text(
        f'# {name}\n\n功能、数据来源与许可、测试步骤、已知限制（规范：SDK 的 docs/spec.md）。\n\n'
        f'```\n{loop}bobo check              # 和商店上传相同的检查\nbobo pack               # dist/{args.id}-0.1.0.zip\n'
        'bobo import --sd E:     # 或 --to <设备 IP>：本地导入，在设备「应用商店 › 导入」安装\n```\n', encoding='utf-8')
    kind = 'ui.json' if args.ui else 'ELF'
    out({'created': str(dest), 'kind': kind},
        f'-> {dest} ({kind} app)\n   next: cd {dest} && bobo push --run   (or: bobo pack && bobo import --sd <TF card>)')


def cmd_build(args):
    import build
    app = app_dir(args.app)
    targets = [args.target] if args.target and not args.all else list(build.TARGETS)
    for t in targets:
        build.build(app, t)


def cmd_check(args):
    import build
    import elfcheck
    import pkgcheck
    path = Path(args.app or '.').resolve()
    reports = []
    if path.suffix == '.zip':
        report = pkgcheck.check_zip(path)
        out(report) if JSON_OUT else pkgcheck.print_report(report)
        sys.exit(0 if report['ok'] else 1)
    if path.suffix == '.elf':
        reports.append(elfcheck.check(path, args.target, args.api))
    elif not args.elf_only:
        # The whole package, the way the store checks an upload (and the device's 导入 before it installs).
        app = app_dir(path)
        lua_report = None
        import luatool
        if luatool.is_lua(manifest_of(app)):
            lua_report = luatool.check(app)
            if not JSON_OUT:
                luatool.print_check(lua_report)
            if not lua_report['ok']:
                if JSON_OUT:
                    out({'lua': lua_report})
                sys.exit(1)
        archive = pack_app(app)
        report = pkgcheck.check_zip(archive)
        if JSON_OUT:
            out({'package': report, 'lua': lua_report} if lua_report else report)
        else:
            pkgcheck.print_report(report)
        sys.exit(0 if report['ok'] else 1)
    else:
        app = app_dir(path)
        m = manifest_of(app)
        problems = []
        if not ID_RE.match(m.get('id', '')):
            problems.append(f"app.json id {m.get('id')!r} is not a valid store slug")
        host_api = json.loads((SDK / 'host_symbols.json').read_text(encoding='utf-8'))['api']
        if m.get('api', 1) > host_api:
            problems.append(f"app.json api {m.get('api')} is newer than this SDK ({host_api})")
        if len((app / 'app.json').read_bytes()) > 8192:
            problems.append('app.json is larger than 8 KB (the device refuses it)')
        for p in problems:
            print('ERROR', p)
        targets = [args.target] if args.target else list(build.TARGETS)
        if m.get('elf'):
            for t in targets:
                dest = build.build(app, t)
                reports.append(elfcheck.check(dest / 'app.elf', t, m.get('api', 1)))
        if problems:
            reports.append({'ok': False, 'errors': problems, 'file': 'app.json'})
    for r in reports:
        if not JSON_OUT:
            print(f"{r['file']}: {'OK' if r['ok'] else 'REJECTED'} target {r.get('target')}, "
                  f"needs API {r.get('required_api')}")
            for e in r['errors']:
                print('  ERROR', e)
    if JSON_OUT:
        out(reports)
    sys.exit(0 if all(r['ok'] for r in reports) else 1)


def pack_app(app, quiet=False):
    """Runs pack.py (build both ELFs, check, zip); returns dist/<id>-<version>.zip. Light apps are packed from
    dist/stage/ (app.json, the bundled main.lua, icon.png)."""
    import luatool
    m = manifest_of(app)
    src = luatool.stage(app) if luatool.is_lua(m) else app
    r = subprocess.run([sys.executable, str(SDK / 'pack.py'), str(src), '--no-check', '--out', str(app / 'dist')],
                       stdout=subprocess.DEVNULL if quiet or JSON_OUT else None)
    if r.returncode:
        sys.exit(r.returncode)
    return app / 'dist' / f"{m['id']}-{m['version']}.zip"


def lua_app(path):
    import luatool
    app = app_dir(path)
    if not luatool.is_lua(manifest_of(app)):
        die(f'{app} is not a light app (app.json "runtime": "lua")')
    return app, luatool


def cmd_sim(args):
    app, luatool = lua_app(args.app)
    sys.exit(luatool.sim(app, args.script, args.out, args.board, args.shots))


def cmd_bundle(args):
    app, luatool = lua_app(args.app)
    main = luatool.bundle(app)
    out({'main': str(main), 'bytes': main.stat().st_size}, f'-> {main} ({main.stat().st_size} bytes of 65536)')


def cmd_preview(args):
    app, luatool = lua_app(args.app)
    luatool.preview(app, args.port)


def cmd_pack(args):
    import pkgcheck
    app = app_dir(args.app)
    archive = pack_app(app)
    report = pkgcheck.check_zip(archive)
    if JSON_OUT:
        out({'package': str(archive), 'report': report})
    else:
        pkgcheck.print_report(report)
        print(f'-> {archive}\n   local install: bobo import {archive.name} --sd <TF card drive> | --to <device IP>, '
              'then 应用商店 › 导入 on the device')
    sys.exit(0 if report['ok'] else 1)


def post_package(url, archive, headers, fields=None):
    """multipart/form-data POST of the zip as field 'package'; returns (status, body text)."""
    boundary = uuid.uuid4().hex
    body = b''
    for key, value in (fields or {}).items():
        body += (f'--{boundary}\r\nContent-Disposition: form-data; name="{key}"\r\n\r\n{value}\r\n').encode()
    body += (f'--{boundary}\r\nContent-Disposition: form-data; name="package"; filename="{Path(archive).name}"\r\n'
             'Content-Type: application/zip\r\n\r\n').encode() + Path(archive).read_bytes() + \
        f'\r\n--{boundary}--\r\n'.encode()
    req = urllib.request.Request(url, data=body, method='POST', headers={
        **headers, 'Content-Type': f'multipart/form-data; boundary={boundary}', 'User-Agent': 'bobo-sdk'})
    try:
        with urllib.request.urlopen(req, timeout=120) as resp:
            return resp.status, resp.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode('utf-8', 'replace')
    except urllib.error.URLError as e:
        die(f'{url}: {e.reason}')


def cmd_import(args):
    """Local install without the store: the zip goes to the device's import folder; the user installs it
    on the device (应用商店 › 导入), which runs the store's checks for its own board first."""
    import pkgcheck
    src = Path(args.app or '.').resolve()
    archive = src if src.suffix == '.zip' else pack_app(app_dir(src), quiet=True)
    report = pkgcheck.check_zip(archive)
    if not report['ok'] and not JSON_OUT:
        pkgcheck.print_report(report)
        print('note: the device will refuse what the store refuses; importing anyway', file=sys.stderr)
    if args.sd:
        root = Path(args.sd if len(args.sd) > 2 or not args.sd.endswith(':') else args.sd + '\\')
        if not root.is_dir():
            die(f'{root}: not a folder (the TF card in a card reader, or the device in USB drive mode)')
        dest = root / IMPORT_DIR / archive.name
        dest.parent.mkdir(exist_ok=True)
        shutil.copyfile(archive, dest)
        out({'copied': str(dest)}, f'copied {archive.name} -> {dest}\n   eject the card, then on the device: '
                                   '应用商店 › 导入 › 安装')
        return
    if args.to:
        host = args.to if args.to.startswith('http') else f'http://{args.to}'
        status, body = post_package(host.rstrip('/') + '/api/apps/import', archive, {})
        try:
            data = json.loads(body)
        except ValueError:
            die(f'{host}: HTTP {status}: {body[:300]} (is 应用商店 › 导入 › 网页导入 on, or the 传输 page open?)')
        if not data.get('ok'):
            die(f"{host}: {data.get('message') or data.get('error')}")
        pkg = data.get('package', {})
        verdict = 'ready to install' if pkg.get('ok') else 'the device cannot install it: ' + '; '.join(
            pkg.get('problems', []))
        out(data, f"uploaded {archive.name} to {host}: {verdict}\n   on the device: 应用商店 › 导入 › 安装")
        return
    die(f'{archive}\nwhere to? --sd <TF card drive, e.g. E:> copies it to /{IMPORT_DIR}/, --to <device IP> uploads it '
        '(device: 应用商店 › 导入 › 网页导入 shows the address). Or copy it there by hand.')


# --- Commands: device ----------------------------------------------------------------------------

def run_device(args, fn):
    dev, info = connect(args)
    try:
        return fn(dev, info)
    except DeviceError as e:
        die(f'{e}' + (f'\n{hint(e)}' if hint(e) else ''))
    finally:
        dev.close()


def put_file(dev, local, remote):
    data = Path(local).read_bytes()
    begin = dev.call('fs.put', {'op': 'begin', 'path': remote, 'size': len(data),
                                'sha256': hashlib.sha256(data).hexdigest()})
    step = min(512, begin['chunk_max'])
    import base64
    offset = 0
    while offset < len(data):
        piece = data[offset:offset + step]
        args = {'op': 'data', 'offset': offset, 'crc32': f'{zlib.crc32(piece):08x}',
                'data': base64.b64encode(piece).decode()}
        try:
            offset = dev.call('fs.put', args, timeout=4, retries=3)['written']
        except DeviceError as e:
            if e.code == 'bad_offset':
                offset = e.frame['error']['written']  # resume where the card is
            elif e.code == 'crc_mismatch':
                continue
            else:
                raise
    dev.call('fs.put', {'op': 'commit'}, timeout=15)
    return len(data)


def cmd_push(args):
    import build

    def go(dev, info):
        if not info.get('dev_mode'):
            raise DeviceError('dev_mode_off', 'pushing an app needs Developer Mode')
        target = info['target']
        src = app_dir(args.app)
        if (src / 'src').is_dir() or (src / 'icon.png').exists() or (src / 'files').is_dir():
            folder = build.build(src, target)  # an app source folder: build for this board
        else:
            folder = src  # an install folder (dist/<target>/<id>/) or a cloud app (app.json, mcp.json, ui.json)
        app_id = manifest_of(folder)['id']
        files = [p for p in sorted(folder.rglob('*')) if p.is_file() and not p.name.endswith('.debug.elf')]
        stage = f'dev/pkg/{app_id}'
        try:
            dev.call('fs.rm', {'path': stage, 'recursive': True}, timeout=15)
        except DeviceError as e:
            if e.code != 'not_found':
                raise
        t0, total = time.time(), 0
        for f in files:
            rel = f.relative_to(folder).as_posix()
            total += put_file(dev, f, f'{stage}/{rel}')
            if not JSON_OUT:
                print(f'  {rel}: {f.stat().st_size} bytes')
        result = dev.call('app.install', {'from': stage, 'run': bool(args.run)}, timeout=30, retries=0)
        result.update({'files': len(files), 'bytes': total, 'seconds': round(time.time() - t0, 1), 'target': target})
        out(result, f"installed {app_id} on {info['board']} ({len(files)} files, {total} bytes, "
                    f"{result['seconds']} s)" + (', running' if result.get('started') else ''))
    run_device(args, go)


def cmd_simple(cmd, argmap=None, timeout=20, text=None, retries=2):
    def handler(args):
        def go(dev, info):
            data = dev.call(cmd, argmap(args) if argmap else {}, timeout=timeout, retries=retries)
            out(data, text(data) if text and not JSON_OUT else None)
        run_device(args, go)
    return handler


def cmd_logs(args):
    def go(dev, info):
        dev.call('log.subscribe', {'app': args.app or ''})
        end = time.time() + args.seconds if args.seconds else None
        if not JSON_OUT:
            print(f"logs from {info['board']} on {dev.port} (Ctrl+C stops)", file=sys.stderr)
        try:
            while end is None or time.time() < end:
                try:
                    ev = dev.events.get(timeout=0.2)
                except queue.Empty:
                    ev = None
                if ev:
                    if JSON_OUT:
                        print(json.dumps(ev, ensure_ascii=False), flush=True)
                    elif ev['ev'] == 'log':
                        print(f"{ev['t'] / 1000:9.3f} {ev['app']}: {ev['msg']}", flush=True)
                    elif ev['ev'] == 'app':
                        extra = {k: v for k, v in ev.items() if k not in ('ev', 'state', 'app')}
                        print(f"== {ev['app']} {ev['state']} {extra if extra else ''}", flush=True)
                    else:
                        print(f'== {ev}', flush=True)
                while args.raw and not dev.text.empty():
                    print(dev.text.get_nowait(), flush=True)
        except KeyboardInterrupt:
            pass
        finally:
            try:
                dev.call('log.subscribe', {'off': True}, timeout=2, retries=0)
            except DeviceError:
                pass
    run_device(args, go)


def pbm_to_png(pbm, path):
    head = re.match(rb'P4\s+(\d+)\s+(\d+)\s', pbm)
    w, h = int(head.group(1)), int(head.group(2))
    rows, stride = pbm[head.end():], (w + 7) // 8
    raw = b''.join(b'\x00' + bytes(255 - b for b in rows[y * stride:(y + 1) * stride]) for y in range(h))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 1, 0, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))
    return w, h


def cmd_shot(args):
    def go(dev, info):
        t0 = time.time()
        data, blob = dev.blob('screen.capture', {'format': 'pbm'})
        path = Path(args.output).resolve()
        if path.suffix.lower() == '.pbm':
            path.write_bytes(blob)
        else:
            pbm_to_png(blob, path)
        res = {'file': str(path), 'width': data['width'], 'height': data['height'], 'bytes': data['size'],
               'sha256': data['sha256'], 'seconds': round(time.time() - t0, 2)}
        out(res, f"saved {path} ({data['width']}x{data['height']}, {res['seconds']} s, sha256 verified)")
    run_device(args, go)


def cmd_get(args):
    def go(dev, info):
        data, blob = dev.blob('fs.get', {'path': args.path})
        Path(args.output).write_bytes(blob)
        out(dict(data, file=args.output), f"saved {args.output} ({len(blob)} bytes, sha256 verified)")
    run_device(args, go)


def find_debug_elf(report, args, target):
    """The unstripped image of the crashed app.elf, matched by sha256."""
    sha = report.get('app', {}).get('sha256', '')
    if args.elf:
        return Path(args.elf)
    app_id = report.get('app', {}).get('id')
    roots = [Path(args.app).resolve()] if args.app else []
    roots += [Path.cwd()] if (Path.cwd() / 'app.json').exists() else []
    if app_id:
        roots.append(Path.cwd() / app_id)
        for base in (SDK / 'apps', SDK / 'examples', Path.cwd() / 'app-sdk' / 'apps'):
            if base.is_dir():  # app folders whose app.json has this id
                for folder in base.iterdir():
                    try:
                        if manifest_of(folder).get('id') == app_id:
                            roots.append(folder)
                    except (OSError, ValueError):
                        pass
    for root in roots:
        for cand in sorted((root / 'dist' / 'symbols').glob(f'*-{sha[:16]}.debug.elf')):
            return cand
    return None


def symbolize(report, args, target, info_target):
    import build
    elf = find_debug_elf(report, args, target)
    app = report.get('app') or {}
    if not elf:
        print(f"no app.debug.elf for sha256 {app.get('sha256', '?')[:16]}: build the same source again "
              '(bobo.py build) or pass --app/--elf', file=sys.stderr)
        return []
    regions = [(int(r['addr'], 16), int(r['size']), int(r['link'], 16)) for r in app.get('regions', [])]
    xtensa = report.get('arch') == 'xtensa'

    def to_link(addr, ret):
        for i, (base, size, link) in enumerate(regions):
            cand = addr
            if xtensa and ret:
                cand = (addr & 0x3FFFFFFF) | (base & 0xC0000000)  # window bits of a return address
            if base <= cand < base + size:
                if i != 0:
                    return None  # data, not code
                return cand - base + link - ((3 if xtensa else 2) if ret else 0)
        return None

    picks = []
    regs = report.get('regs', {})
    if 'pc' in regs:
        picks.append(('pc', int(regs['pc'], 16), False))
    if 'ra' in regs:
        picks.append(('ra', int(regs['ra'], 16), True))
    for i, a in enumerate(report.get('backtrace', [])[1:]):
        picks.append((f'bt{i + 1}', int(a, 16), False))  # already call sites
    seen = set()
    for row in report.get('stack', []):
        for w in row['words']:
            v = int(w, 16)
            if v not in seen:
                seen.add(v)
                picks.append(('stack', v, True))
    rows, addrs = [], []
    for label, addr, ret in picks:
        link = to_link(addr, ret)
        if link is not None:
            rows.append((label, addr, link))
            addrs.append(f'0x{link:x}')
    if not rows:
        print('no address of the report is in the app code (the crash is in the firmware: see its backtrace)')
        return []
    tool = build.tool(target, 'addr2line')
    # -a prints each address before its frames; -i adds one function/location pair per inlined caller.
    res = subprocess.run([tool, '-a', '-f', '-i', '-C', '-e', str(elf), *addrs], capture_output=True, text=True)
    groups = []
    for line in res.stdout.splitlines():
        if re.fullmatch(r'0x[0-9a-fA-F]+', line.strip()):
            groups.append([])
        elif groups:
            groups[-1].append(line)
    result = []
    for (label, addr, link), lines in zip(rows, groups):
        frames = [(lines[i], re.sub(r' \(discriminator \d+\)', '', lines[i + 1])) for i in range(0, len(lines) - 1, 2)]
        func, loc = frames[0] if frames else ('??', '??')
        if label == 'stack' and loc.startswith('??'):
            continue
        row = {'what': label, 'addr': f'0x{addr:08x}', 'app_elf': f'0x{link:x}', 'function': func, 'where': loc}
        if len(frames) > 1:
            row['inlined_into'] = [f'{f} {l}' for f, l in frames[1:]]
        result.append(row)
    return result, elf


def cmd_crash(args):
    def go(dev, info):
        if args.clear:
            dev.call('crash.clear')
            out({'cleared': True}, 'crash report deleted')
            return
        data = dev.call('crash.get', timeout=10)
        if not data.get('exists'):
            out(data, 'no crash report on the device')
            return
        rep = data.get('report')
        if not rep:
            out(data, data.get('text', ''))
            return
        sym = None
        if args.symbolize and rep.get('app'):
            got = symbolize(rep, args, info['target'], info['target'])
            if got:
                sym, elf = got
                rep['symbolized'] = sym
                rep['debug_elf'] = str(elf)
        if JSON_OUT:
            out(rep)
            return
        print(f"firmware {rep.get('version')}  reset: {rep.get('reset_reason')}")
        print(f"panic: {rep.get('panic_reason') or '(exception, see registers)'}")
        regs = rep.get('regs', {})
        if regs:
            print(f"pc {regs['pc']}  ra {regs['ra']}  sp {regs['sp']}  cause {regs['cause']}  addr {regs['vaddr']}")
        if rep.get('backtrace'):
            print('backtrace: ' + ' '.join(rep['backtrace']))
        app = rep.get('app')
        if app:
            print(f"app: {app['id']} {app['version']} ({'running' if app['running'] else 'not running'}) "
                  f"sha256 {app['sha256'][:16]}  pc in app: {rep.get('in_app')}")
        for row in sym or []:
            print(f"  {row['what']:6} {row['addr']} app.elf+{row['app_elf']:8} {row['function']}  {row['where']}")
            for caller in row.get('inlined_into', []):
                print(f"         inlined into {caller}")
        if args.symbolize and app and not sym:
            print('  (nothing symbolized)')
        logs = rep.get('logs', '').strip().splitlines()
        if logs:
            print('last log lines:')
            for line in logs[-8:]:
                print('  ' + line)
    run_device(args, go)


def cmd_text_command(args):
    def go(dev, info):
        line = args.line if args.line.startswith('CMD:') else 'CMD:' + args.line
        dev._send_line(line + '\n')
        end = time.time() + args.wait
        while time.time() < end:
            try:
                text = dev.text.get(timeout=0.1)
            except queue.Empty:
                continue
            if not args.grep or args.grep in text:
                print(text, flush=True)
    run_device(args, go)


def main():
    global JSON_OUT
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default=os.environ.get('BOBO_PORT'))
    ap.add_argument('--json', action='store_true', help='machine-readable output')
    sub = ap.add_subparsers(dest='command', required=True)
    p = sub.add_parser('doctor')
    p.add_argument('--no-device', action='store_true')
    p = sub.add_parser('new')
    p.add_argument('id')
    p.add_argument('--dir')
    p.add_argument('--name')
    p.add_argument('--ui', action='store_true', help='a ui.json app (no code) instead of an ELF app')
    p.add_argument('--lua', action='store_true', help='a light app (Lua, every board) instead of an ELF app')
    p = sub.add_parser('sim')
    p.add_argument('app', nargs='?')
    p.add_argument('script', nargs='?')
    p.add_argument('--board', default='both', choices=('s3', 'plus', 'sf57', 'both', 'all'))
    p.add_argument('--out')
    p.add_argument('--shots', default='named', choices=('none', 'named', 'changed', 'every'))
    sub.add_parser('bundle').add_argument('app', nargs='?')
    p = sub.add_parser('preview')
    p.add_argument('app', nargs='?')
    p.add_argument('--port', type=int, default=8765)
    p = sub.add_parser('build')
    p.add_argument('app', nargs='?')
    p.add_argument('--target', choices=('s3', 's31'))
    p.add_argument('--all', action='store_true')
    p = sub.add_parser('check')
    p.add_argument('app', nargs='?')
    p.add_argument('--target', choices=('s3', 's31'))
    p.add_argument('--api', type=int)
    p.add_argument('--elf-only', action='store_true', help='only build and check the ELFs (no package)')
    sub.add_parser('pack').add_argument('app', nargs='?')
    p = sub.add_parser('import')
    p.add_argument('app', nargs='?', help='an app folder (packed first) or a store zip')
    p.add_argument('--sd', help='the TF card (drive or folder): copies the zip to its /apps-import/')
    p.add_argument('--to', help="the device's address (应用商店 › 导入 › 网页导入): uploads the zip")
    p = sub.add_parser('push')
    p.add_argument('app', nargs='?')
    p.add_argument('--run', action='store_true')
    sub.add_parser('run').add_argument('id')
    sub.add_parser('stop').add_argument('id', nargs='?')
    sub.add_parser('apps').add_argument('--all', action='store_true')
    sub.add_parser('uninstall').add_argument('id')
    p = sub.add_parser('logs')
    p.add_argument('--app')
    p.add_argument('--raw', action='store_true', help='also the plain serial log')
    p.add_argument('--seconds', type=float)
    sub.add_parser('shot').add_argument('-o', '--output', default='screen.png')
    p = sub.add_parser('tap')
    p.add_argument('x', type=int)
    p.add_argument('y', type=int)
    p.add_argument('--long', action='store_true')
    p = sub.add_parser('swipe')
    p.add_argument('dir', nargs='?')
    p.add_argument('coords', nargs='*', type=int)
    sub.add_parser('key').add_argument('name')
    p = sub.add_parser('text')
    p.add_argument('text')
    p.add_argument('--submit', action='store_true')
    sub.add_parser('info')
    sub.add_parser('state')
    sub.add_parser('ls').add_argument('path', nargs='?', default='dev')
    p = sub.add_parser('get')
    p.add_argument('path')
    p.add_argument('-o', '--output', required=True)
    p = sub.add_parser('rm')
    p.add_argument('path')
    p.add_argument('-r', '--recursive', action='store_true')
    p = sub.add_parser('crash')
    p.add_argument('--symbolize', action='store_true')
    p.add_argument('--app')
    p.add_argument('--elf')
    p.add_argument('--clear', action='store_true')
    p = sub.add_parser('cmd')
    p.add_argument('line')
    p.add_argument('--wait', type=float, default=3)
    p.add_argument('--grep')
    p = sub.add_parser('call')
    p.add_argument('cmd')
    p.add_argument('args', nargs='?', default='{}')
    p.add_argument('--timeout', type=float, default=20)
    args = ap.parse_args()
    JSON_OUT = args.json

    def swipe_args(a):
        if a.dir in ('left', 'right', 'up', 'down'):
            return {'dir': a.dir}
        nums = ([int(a.dir)] if a.dir else []) + a.coords
        if len(nums) != 4:
            die('swipe left|right|up|down, or swipe X1 Y1 X2 Y2')
        return dict(zip(('x1', 'y1', 'x2', 'y2'), nums))

    handlers = {
        'doctor': cmd_doctor, 'new': cmd_new, 'build': cmd_build, 'check': cmd_check, 'pack': cmd_pack,
        'import': cmd_import,
        'push': cmd_push, 'logs': cmd_logs, 'shot': cmd_shot, 'get': cmd_get, 'crash': cmd_crash,
        'cmd': cmd_text_command,
        'sim': cmd_sim, 'bundle': cmd_bundle, 'preview': cmd_preview,
        'run': cmd_simple('app.run', lambda a: {'id': a.id}, 30, lambda d: f"{d['id']} running", retries=0),
        'stop': cmd_simple('app.stop', lambda a: {'id': a.id or ''}, 30,
                           lambda d: f"{d['id']} stopped in {d['ms']} ms" +
                           (f", app_main returned {d.get('code')}, stack left {d.get('stack_left')}"
                            if 'code' in d else '') + ('' if d.get('clean') else ' (forced)'), retries=0),
        'apps': cmd_simple('app.list', lambda a: {'all': a.all}, 10,
                           lambda d: '\n'.join(f"{x['id']:24} {x.get('version', ''):10} {x['name']}"
                                               f"{'  elf' if x.get('elf') else ''}" for x in d)),
        'uninstall': cmd_simple('app.uninstall', lambda a: {'id': a.id}, 30, lambda d: f"{d['id']} removed",
                                retries=0),
        'tap': cmd_simple('input.tap', lambda a: {'x': a.x, 'y': a.y, 'long': a.long}, 5),
        'swipe': cmd_simple('input.swipe', swipe_args, 5),
        'key': cmd_simple('input.key', lambda a: {'key': a.name}, 5),
        'text': cmd_simple('input.text', lambda a: {'text': a.text, 'submit': a.submit}, 5),
        'info': cmd_simple('sys.info', None, 5),
        'state': cmd_simple('ui.state', None, 5),
        'ls': cmd_simple('fs.list', lambda a: {'path': a.path}, 15,
                         lambda d: '\n'.join(f"{'d' if e['dir'] else '-'} {e.get('size', ''):>9} {e['name']}"
                                             for e in d['entries'])),
        'rm': cmd_simple('fs.rm', lambda a: {'path': a.path, 'recursive': a.recursive}, 20),
        'call': cmd_simple(args.command == 'call' and args.cmd, lambda a: json.loads(a.args),
                           getattr(args, 'timeout', 20), retries=0),
    }
    handlers[args.command](args)


if __name__ == '__main__':
    main()
