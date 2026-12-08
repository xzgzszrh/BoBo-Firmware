"""BoBo app developer tool: serial console, screenshots and app upload.

Superseded by app-sdk/tools/bobo.py (USB dev protocol: no Wi-Fi, no screen taps, no reboot, any
board). This tool is kept for firmware without the dev protocol (API 5 and older).

usage: python app-sdk/tools/devtool.py --who NAME [--port COMx] <command> [args]

  ports                            list the Espressif USB ports
  cmd LINE... [--wait S]           send serial commands ("CMD:" is added when
              [--gap S] [--grep T] missing), then print device output for S s
  log [--wait S] [--grep T]        print device output
  shot OUT.png                     screenshot of the screen (portrait, S3 or Plus)
  push DIR                         upload a built app folder (dist/<target>/<id>)
                                   to /apps/<id>/ over Wi-Fi (file-transfer
                                   mode), then open 应用, which installs it
  release                          give up the device lock

Select the intended device explicitly with --port or BOBO_PORT. Opening the port never toggles DTR/RTS,
so the board does not reset. Install pyserial in the Python environment used to run this script.

Several agents share the boards. Each device session uses a shared lock (BOBO_DEVICE_LOCK overrides its path)
and stops while another owner used the board in the last 20 minutes; --force
takes it over (ask the user first). --who (or BOBO_AGENT) names the owner.
"""
import argparse
import json
import os
import re
import struct
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from pathlib import Path

import serial
from serial.tools import list_ports

# Preserve the shared lock in a full development checkout.
workspace = next((p for p in Path(__file__).resolve().parents if (p / 'tools/setup/run_platformio.py').is_file()), None)
default_lock = workspace / 'tools/device.lock' if workspace else Path.home() / '.bobo-device.lock'
LOCK = Path(os.environ.get('BOBO_DEVICE_LOCK') or default_lock)
LOCK_STALE_S = 20 * 60
# Framebuffer bytes -> native landscape size (1 bpp, MSB = leftmost, 1 = white).
PANELS = {800 * 480 // 8: (800, 480), 1216 * 684 // 8: (1216, 684)}

sys.stdout.reconfigure(encoding='utf-8', errors='replace')  # GBK consoles


def take_lock(who, force):
    now = time.time()
    try:
        held = json.loads(LOCK.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        held = None
    if held and held.get('owner') != who and now - held.get('time', 0) < LOCK_STALE_S and not force:
        sys.exit(f"device in use by {held['owner']} ({int(now - held['time'])} s ago); "
                 'wait, or ask the user and use --force')
    LOCK.write_text(json.dumps({'owner': who, 'time': now}), encoding='utf-8')


def release_lock(who):
    try:
        if json.loads(LOCK.read_text(encoding='utf-8')).get('owner') == who:
            LOCK.unlink()
    except (OSError, ValueError):
        pass


def espressif_ports():
    return [p for p in list_ports.comports() if p.vid == 0x303A]


def open_port(port):
    if not port:
        sys.exit('select the intended board with --port or BOBO_PORT (use ports to list devices)')
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.dtr, s.rts = port, 115200, 0.1, False, False
    s.open()
    send(s, 'KEEP_AWAKE')  # resets the idle-sleep timer
    return s


def send(s, line):
    if not line.startswith('CMD:'):
        line = 'CMD:' + line
    s.write((line + '\n').encode('utf-8'))


def pump(s, seconds, grep=None, until=None):
    """Prints device lines for `seconds`; returns the first line containing `until`."""
    buf = b''
    end = time.time() + seconds
    while time.time() < end:
        buf += s.read(4096)
        while b'\n' in buf:
            raw, buf = buf.split(b'\n', 1)
            line = raw.decode('utf-8', 'replace').rstrip('\r')
            if not grep or grep in line:
                print(line, flush=True)
            if until and until in line:
                return line
    return None


def write_png(path, w, h, gray):
    """8-bit grayscale PNG from w*h bytes (no Pillow needed)."""
    raw = b''.join(b'\x00' + gray[y * w:(y + 1) * w] for y in range(h))

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))

    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 0, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def shot(s, out):
    s.reset_input_buffer()
    send(s, 'SCREENSHOT')
    buf, data = b'', None
    end = time.time() + 20
    while time.time() < end and data is None:
        buf += s.read(65536)
        i = buf.find(b'SCREENSHOT_START:')
        j = buf.find(b'\n', i) if i >= 0 else -1
        if j > 0:
            size = int(buf[i + 17:j])
            if len(buf) >= j + 1 + size:
                data = buf[j + 1:j + 1 + size]
    if data is None or len(data) not in PANELS:
        sys.exit('no screenshot received')
    w, h = PANELS[len(data)]
    bits = [bytes(255 if (b >> (7 - k)) & 1 else 0 for k in range(8)) for b in range(256)]
    land = b''.join(bits[b] for b in data)
    # The UI is portrait: rotate the landscape panel memory 90 degrees clockwise.
    portrait = b''.join(land[(h - 1) * w + y::-w] for y in range(w))
    write_png(out, h, w, portrait)
    print(f'saved {out} ({h}x{w})')


def reopen(s, boot_s=12):
    """Waits out a device restart (the USB port goes away for a moment)."""
    port = s.port
    s.close()
    print('device restarting ...', flush=True)
    time.sleep(8)
    for _ in range(30):
        try:
            s.port = port
            s.open()
            break
        except serial.SerialException:
            time.sleep(1)
    else:
        sys.exit(f'{port} did not come back after the restart')
    pump(s, boot_s, grep='[MAIN]')


def device_ip(s):
    s.reset_input_buffer()
    send(s, 'DEVICE_IP')
    line = pump(s, 4, grep='Address=', until='Address=')
    m = re.search(r'Address=(\d+\.\d+\.\d+\.\d+)', line or '')
    return m.group(1) if m and m.group(1) != '0.0.0.0' else None


def push(s, folder):
    folder = Path(folder).resolve()
    app_id = json.loads((folder / 'app.json').read_text(encoding='utf-8'))['id']
    # dist/<target>/<id>: the first row of the network-mode list (加入网络)
    # sits ~145 px down on the S3 and 1.25x that on the Plus.
    plus = folder.parent.name == 's31'
    send(s, 'GO_TRANSFER')
    # Leaving an open file-transfer screen restarts the device first.
    if pump(s, 3, grep='Silent restart', until='Silent restart'):
        reopen(s)
        send(s, 'GO_TRANSFER')
        pump(s, 3)
    send(s, f'TAP:{342 if plus else 240}:{181 if plus else 145}')
    ip = None
    for _ in range(15):
        time.sleep(2)
        ip = device_ip(s)
        if ip:
            break
    if not ip:
        sys.exit('no IP address: is Wi-Fi configured on the device?')
    # Direct LAN access: system proxies (Clash) would swallow the request.
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def dav(method, path, data=None):
        req = urllib.request.Request(f'http://{ip}{urllib.parse.quote(path)}', data=data, method=method)
        for attempt in range(20):  # the web server starts a few seconds after Wi-Fi
            try:
                with opener.open(req, timeout=30) as r:
                    return r.status
            except urllib.error.HTTPError as e:
                return e.code
            except OSError:
                time.sleep(1.5)
        sys.exit(f'{ip} does not answer; take a screenshot: is the device in file-transfer mode (加入网络)?')

    dirs = ['/apps', f'/apps/{app_id}'] + [f'/apps/{app_id}/{p.relative_to(folder).as_posix()}'
                                           for p in sorted(folder.rglob('*')) if p.is_dir()]
    for d in dirs:
        status = dav('MKCOL', d)
        if status not in (201, 405):  # 405: already there
            sys.exit(f'MKCOL {d}: HTTP {status}')
    for f in sorted(p for p in folder.rglob('*') if p.is_file()):
        rel = f.relative_to(folder).as_posix()
        status = dav('PUT', f'/apps/{app_id}/{rel}', f.read_bytes())
        print(f'{rel}: {f.stat().st_size} bytes, HTTP {status}')
        if status not in (200, 201, 204):
            sys.exit('upload failed')
    # Leaving file-transfer mode restarts the device; the USB port goes away
    # for a moment.
    send(s, 'BTN:BACK')
    reopen(s)
    send(s, 'GO_APPS')
    pump(s, 3)
    send(s, 'APPS:LIST')  # rescans: moves /apps/<id>/ into /.bobo/apps/
    pump(s, 5, until='OK:APPS')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--who', default=os.environ.get('BOBO_AGENT'))
    ap.add_argument('--port', default=os.environ.get('BOBO_PORT'))
    ap.add_argument('--force', action='store_true')
    sub = ap.add_subparsers(dest='command', required=True)
    sub.add_parser('ports')
    p = sub.add_parser('cmd')
    p.add_argument('lines', nargs='+')
    p.add_argument('--wait', type=float, default=3)
    p.add_argument('--gap', type=float, default=1.5)
    p.add_argument('--grep')
    p = sub.add_parser('log')
    p.add_argument('--wait', type=float, default=10)
    p.add_argument('--grep')
    sub.add_parser('shot').add_argument('out')
    sub.add_parser('push').add_argument('folder')
    sub.add_parser('release')
    args = ap.parse_args()

    if args.command == 'ports':
        for p in espressif_ports():
            print(p.device, p.serial_number, p.description)
        return
    if not args.who:
        sys.exit('name yourself with --who NAME or BOBO_AGENT (the device lock records the owner)')
    if args.command == 'release':
        release_lock(args.who)
        return
    take_lock(args.who, args.force)
    try:
        s = open_port(args.port)
    except (SystemExit, serial.SerialException):
        release_lock(args.who)  # never connected: do not hold the board
        raise
    try:
        if args.command == 'cmd':
            for i, line in enumerate(args.lines):
                send(s, line)
                pump(s, args.gap if i + 1 < len(args.lines) else args.wait, args.grep)
        elif args.command == 'log':
            pump(s, args.wait, args.grep)
        elif args.command == 'shot':
            shot(s, args.out)
        elif args.command == 'push':
            push(s, args.folder)
    finally:
        s.close()
        take_lock(args.who, True)  # refresh the timestamp: the board was in use until now


if __name__ == '__main__':
    main()
