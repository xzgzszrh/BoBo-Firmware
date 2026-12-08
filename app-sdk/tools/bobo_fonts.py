#!/usr/bin/env python3
"""bobo_fonts.py - fonts on a BoBo device's SD card over the USB cable (the font.* commands,
docs/font-protocol.md): what the BoBo website's flash page does, from the command line.

  info                        font.info: the families on the card, the system font's state
  install FILE... --family F [--display-name N] [--mode replace|add] [--dry-run]
                              import local files (.ttf/.otf/.cpfont, LICENSE.txt) as one family
  catalog --site URL        the cloud font catalog against the card: installed, update, missing
  get FAMILY --site URL [--dry-run]
                              download a catalog family here, check it against the catalog, import it
  rm FAMILY                   font.rm (the last edition of the system font stays)
  abort                       font.abort {}: ends a session a host left behind
  selftest                    the host flow against an in-process model of the device (no hardware):
                              lost replies, damaged and short chunks, wrong offsets

The board is found as bobo.py finds it (sys.info on every USB serial port; --port or BOBO_PORT picks
one). Opening the port never resets the board. --json prints the protocol's data. Needs pyserial for
the device commands (python -m pip install pyserial).
"""
import argparse
import hashlib
import json
import os
import random
import re
import sys
import time
import urllib.parse
import urllib.request
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bobo  # noqa: E402  (the connection, error and output helpers)
from bobo import DeviceError, die, out  # noqa: E402

LICENSE = 'LICENSE.txt'
CATALOG_PATH = '/api/fonts/v2/fonts.json'
# FontInstaller::isValidFontFilename: [A-Za-z0-9_-] and .ttf / .otf (any case) or .cpfont.
FONT_NAME = re.compile(r'^[A-Za-z0-9_-]+\.((?i:ttf|otf)|cpfont)$')


# --- Transport -------------------------------------------------------------------------------------

class UsbTransport:
    """font.* over bobo.Device. font.data writes its request line and the raw payload in one go."""

    def __init__(self, dev):
        self.dev = dev

    def call(self, cmd, args, timeout):
        return self.dev.call(cmd, args, timeout=timeout, retries=0)

    def data(self, args, payload, timeout):
        dev = self.dev
        dev.next_id += 1
        rid = dev.next_id
        line = 'BOBO:' + json.dumps({'id': rid, 'cmd': 'font.data', 'args': args}, separators=(',', ':')) + '\n'
        dev.ser.write(line.encode('ascii') + payload)
        dev.last_sent = time.time()
        end = time.time() + timeout
        with dev.lock:
            while rid not in dev.replies and time.time() < end:
                dev.lock.wait(0.1)
            frame = dev.replies.pop(rid, None)
        if frame is None:
            raise DeviceError('timeout', f'no answer to font.data within {timeout:.0f} s')
        if frame.get('ok'):
            return frame.get('data')
        err = frame.get('error') or {}
        raise DeviceError(err.get('code', 'error'), err.get('msg', ''), frame)


# --- The host flow (docs/font-protocol.md "Host flow") -----------------------------------------------

def call_retrying(t, cmd, args, timeout, tries=3):
    """An idempotent command: a lost reply is asked for again."""
    for attempt in range(tries):
        try:
            return t.call(cmd, args, timeout)
        except DeviceError as e:
            if e.code != 'timeout' or attempt == tries - 1:
                raise


def send_chunks(t, s, chunk_max, name, data, off, progress=None):
    """font.data from `off` to the end, stop-and-wait, with the protocol's retry rules."""
    trouble = 0
    while off < len(data):
        piece = data[off:off + chunk_max]
        args = {'s': s, 'off': off, 'len': len(piece), 'crc': zlib.crc32(piece)}
        try:
            off = int(t.data(args, piece, 8)['off'])
            trouble = 0
        except DeviceError as e:
            trouble += 1
            if trouble > 10:
                raise
            if e.code in ('crc', 'short', 'timeout'):
                continue  # the same chunk again; after a lost reply the device answers without writing twice
            if e.code == 'offset':
                off = int(e.frame['error']['at'])  # continue where the card is
                continue
            raise
        if progress:
            progress(name, off, len(data))
    return off


def send_file(t, s, chunk_max, name, data, progress=None):
    """font.open, the chunks, font.close. Returns the close data."""
    sha = hashlib.sha256(data).hexdigest()
    call_retrying(t, 'font.open', {'s': s, 'name': name, 'size': len(data), 'sha256': sha}, 10)
    send_chunks(t, s, chunk_max, name, data, 0, progress)
    for attempt in range(4):
        try:
            result = call_retrying(t, 'font.close', {'s': s}, 20)
            break
        except DeviceError as e:
            if e.code != 'offset' or attempt == 3:
                raise
            send_chunks(t, s, chunk_max, name, data, int(e.frame['error']['at']), progress)  # what it lacks
    if result.get('sha256') != sha or result.get('size') != len(data):
        raise DeviceError('checksum', f'{name}: the device reports {result}')
    return result


def order_files(files):
    """Font files in the given order, LICENSE.txt last (as the website sends them)."""
    return [f for f in files if f[0] != LICENSE] + [f for f in files if f[0] == LICENSE]


def install(t, family, files, display_name=None, mode='replace', progress=None):
    """One family: font.begin, every file, font.commit; font.abort when anything fails."""
    info = call_retrying(t, 'font.info', {}, 20)
    if info.get('busy') == 'session':
        t.call('font.abort', {}, 10)  # left by a host that went away
    args = {'family': family, 'mode': mode, 'total': sum(len(d) for _, d in files)}
    if display_name:
        args['display_name'] = display_name
    begin = t.call('font.begin', args, 20)
    s, chunk_max = begin['s'], int(begin['chunk_max'])
    try:
        for name, data in order_files(files):
            send_file(t, s, chunk_max, name, data, progress)
        return t.call('font.commit', {'s': s}, 120)
    except BaseException:
        try:
            t.call('font.abort', {'s': s}, 10)
        except DeviceError:
            pass
        raise


# --- Catalog -----------------------------------------------------------------------------------------

def fetch(url, timeout=60):
    req = urllib.request.Request(url, headers={'User-Agent': 'bobo-fonts'})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def load_catalog(site):
    doc = json.loads(fetch(site.rstrip('/') + CATALOG_PATH).decode('utf-8'))
    if doc.get('version') != 2:
        die(f'catalog version {doc.get("version")}: this tool reads version 2')
    base = urllib.parse.urljoin(site.rstrip('/') + '/', doc.get('baseUrl') or '')
    return base, doc.get('families') or []


def version_tuple(text):
    return tuple(int(x) for x in re.findall(r'\d+', (text or '').split('-')[0])[:3])


def family_status(entry, installed):
    """installed / update / missing, as the website shows it."""
    have = next((f for f in installed if f['family'] == entry['name']), None)
    if not have:
        return 'missing'
    files = {f['name']: f for f in have.get('files') or []}
    for f in entry.get('files') or []:
        got = files.get(f['name'])
        if not got or got.get('size') != f['size'] or (got.get('sha256') or '').lower() != f['sha256'].lower():
            return 'update'
    return 'installed'


def download_family(base, entry, quiet=False):
    files = []
    for f in entry['files']:
        if not FONT_NAME.match(f['name']):
            die(f'the catalog names an invalid file: {f["name"]}')
        data = fetch(base + f['name'], timeout=300)
        if len(data) != f['size'] or hashlib.sha256(data).hexdigest() != f['sha256'].lower():
            die(f'{f["name"]}: the download does not match the catalog (size or sha256)')
        if not quiet:
            print(f'  downloaded {f["name"]}: {len(data)} bytes, sha256 ok', file=sys.stderr)
        files.append((f['name'], data))
    url = entry.get('licenseUrl') or ''
    if url.startswith('https://'):
        try:
            files.append((LICENSE, fetch(url)))
        except OSError as e:
            print(f'  licence text not fetched ({e}); installing without it', file=sys.stderr)
    return files


# --- Commands ----------------------------------------------------------------------------------------

def with_device(args, fn):
    dev, info = bobo.connect(args)
    try:
        if not info.get('font_protocol'):
            die(f'{info.get("version")}: this firmware cannot import fonts over USB (no font_protocol in sys.info); '
                'update BoBoOS first')
        return fn(UsbTransport(dev), info)
    except DeviceError as e:
        die(str(e))
    finally:
        dev.close()


def printer():
    last = {'at': 0.0}

    def progress(name, done, total):
        if bobo.JSON_OUT or (time.time() - last['at'] < 0.5 and done < total):
            return
        last['at'] = time.time()
        print(f'\r  {name}: {done * 100 // max(total, 1):3d}% ({done}/{total})', end='\n' if done >= total else '',
              file=sys.stderr, flush=True)
    return progress


def local_files(paths):
    files = []
    for p in map(Path, paths):
        if p.name != LICENSE and not FONT_NAME.match(p.name):
            die(f'{p.name}: a .ttf, .otf or .cpfont name ([A-Za-z0-9_-]) or LICENSE.txt')
        files.append((p.name, p.read_bytes()))
    return files


def plan_text(family, files, chunk_max=4096):
    lines = [f'{family}: {len(files)} file(s), {sum(len(d) for _, d in files)} bytes']
    for name, data in order_files(files):
        lines.append(f'  {name}: {len(data)} bytes, {-(-len(data) // chunk_max)} chunks of {chunk_max}, '
                     f'sha256 {hashlib.sha256(data).hexdigest()}')
    return '\n'.join(lines)


def cmd_info(args):
    def go(t, info):
        data = call_retrying(t, 'font.info', {}, 20)
        lines = [f"{data['board']} {data['version']} (build {data['build']}), card "
                 f"{'ready' if data['card'].get('ready') else 'missing'}, system font {data['sysfont']['state']}"
                 + (f", busy: {data['busy']}" if data.get('busy') else '')]
        for fam in data['families']:
            tag = ' [' + fam['system'] + ']' if fam.get('system') else ''
            lines.append(f"  {fam['family']}{tag}{' (reading)' if fam.get('reader') else ''}"
                         + (f"  {fam['display_name']}" if fam.get('display_name') else ''))
            for f in fam['files']:
                lines.append(f"      {f['name']:40} {f['size']:>10}  {(f.get('sha256') or '-')[:16]}")
        out(data, '\n'.join(lines))
    with_device(args, go)


def cmd_install(args):
    files = local_files(args.files)
    if args.dry_run:
        out({'family': args.family, 'files': [{'name': n, 'size': len(d)} for n, d in files]},
            plan_text(args.family, files))
        return

    def go(t, info):
        t0 = time.time()
        result = install(t, args.family, files, args.display_name, args.mode, printer())
        out(result, f"installed {result['family']} ({len(result['files'])} files) in {time.time() - t0:.1f} s; "
                    f"system font {result['sysfont']['state']}")
    with_device(args, go)


def cmd_catalog(args):
    base, families = load_catalog(args.site)

    def go(t, info):
        data = call_retrying(t, 'font.info', {}, 20)
        rows = []
        for entry in families:
            need = entry.get('minFirmware') or ''
            usable = not need or version_tuple(info.get('version')) >= version_tuple(need)
            rows.append({'family': entry['name'], 'display_name': entry.get('displayName'),
                         'system': bool(entry.get('system')), 'status': family_status(entry, data['families']),
                         'bytes': sum(f['size'] for f in entry.get('files') or []),
                         'installable': usable, 'min_firmware': need or None})
        out(rows, '\n'.join(f"{r['status']:10} {r['family']:28} {r['bytes']:>10}"
                            f"{'  [system]' if r['system'] else ''}"
                            f"{'' if r['installable'] else '  needs BoBoOS ' + r['min_firmware']}" for r in rows))
    with_device(args, go)


def cmd_get(args):
    base, families = load_catalog(args.site)
    entry = next((e for e in families if e['name'] == args.family), None)
    if not entry:
        die(f'{args.family} is not in the catalog ({", ".join(e["name"] for e in families)})')
    files = download_family(base, entry, quiet=bobo.JSON_OUT)
    if args.dry_run:
        out({'family': entry['name'], 'files': [{'name': n, 'size': len(d)} for n, d in files]},
            plan_text(entry['name'], files))
        return

    def go(t, info):
        need = entry.get('minFirmware') or ''
        if need and version_tuple(info.get('version')) < version_tuple(need):
            die(f"{entry['name']} needs BoBoOS {need}; the device runs {info.get('version')}")
        t0 = time.time()
        result = install(t, entry['name'], files, entry.get('displayName') or None, 'replace', printer())
        out(result, f"installed {result['family']} in {time.time() - t0:.1f} s; "
                    f"system font {result['sysfont']['state']}")
    with_device(args, go)


def cmd_rm(args):
    def go(t, info):
        result = t.call('font.rm', {'family': args.family}, 30)
        out(result, f"removed {result['family']}; system font {result['sysfont']['state']}")
    with_device(args, go)


def cmd_abort(args):
    def go(t, info):
        out(call_retrying(t, 'font.abort', {}, 10), 'no session open')
    with_device(args, go)


# --- Self-test: the host flow against a model of the device ------------------------------------------

class FakeDevice:
    """font.* as FontUsb.cpp answers it (sessions, offsets, repeats, CRC, checksum, commit), on a dict
    'card'; it loses replies, damages and cuts chunks at random to drive the host's retry paths."""

    def __init__(self, rng, chunk_max=4096, faults=0.15):
        self.rng, self.chunk_max, self.faults = rng, chunk_max, faults
        self.card, self.session, self.next_s = {}, None, 100
        self.stats = {'lost': 0, 'damaged': 0, 'short': 0, 'repeats': 0}

    def fail(self, code, **extra):
        raise DeviceError(code, code, {'error': dict(code=code, msg=code, **extra)})

    def maybe_lose(self, reply):
        if self.rng.random() < self.faults / 3:
            self.stats['lost'] += 1
            raise DeviceError('timeout', 'lost reply')  # the device acted; its answer never arrived
        return reply

    def check(self, args):
        if not self.session or args.get('s') != self.session['s']:
            self.fail('no_session')
        return self.session

    def call(self, cmd, args, timeout):
        if cmd == 'font.info':
            return {'families': [{'family': k, 'files': [{'name': n, 'size': len(d),
                                                          'sha256': hashlib.sha256(d).hexdigest()}
                                                         for n, d in v.items()]} for k, v in self.card.items()],
                    'busy': 'session' if self.session else None, 'sysfont': {'state': 'ok'}}
        if cmd == 'font.abort':
            if self.session and args.get('s') in (None, self.session['s']):
                self.session = None
            return {}
        if cmd == 'font.begin':
            if self.session:
                self.fail('busy', reason='session')
            self.next_s += 1
            self.session = {'s': self.next_s, 'family': args['family'], 'mode': args['mode'], 'files': {},
                            'open': None}
            return {'s': self.next_s, 'chunk_max': self.chunk_max, 'free_bytes': 1 << 30}
        ses = self.check(args)
        if cmd == 'font.open':
            ses['files'].pop(args['name'], None)
            ses['open'] = {'name': args['name'], 'size': args['size'], 'sha': args['sha256'], 'buf': bytearray(),
                           'last': None}
            return self.maybe_lose({'s': ses['s'], 'name': args['name']})
        if cmd == 'font.close':
            f = ses['open']
            if not f:
                if ses['files']:
                    name, data = list(ses['files'].items())[-1]
                    return {'name': name, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                self.fail('not_open')
            if len(f['buf']) < f['size']:
                self.fail('offset', at=len(f['buf']))
            got = hashlib.sha256(bytes(f['buf'])).hexdigest()
            ses['open'] = None
            if got != f['sha']:
                self.fail('checksum', sha256=got)
            ses['files'][f['name']] = bytes(f['buf'])
            return self.maybe_lose({'name': f['name'], 'size': f['size'], 'sha256': got})
        if cmd == 'font.commit':
            if ses['open'] or not [n for n in ses['files'] if n != LICENSE]:
                self.fail('incomplete')
            fam = self.card.setdefault(ses['family'], {})
            if ses['mode'] == 'replace':
                fam.clear()
            fam.update(ses['files'])
            self.session = None
            return {'family': ses['family'], 'files': [{'name': n} for n in fam], 'sysfont': {'state': 'ok'}}
        self.fail('unknown_command')

    def data(self, args, payload, timeout):
        payload = bytearray(payload)
        roll = self.rng.random()
        if roll < self.faults / 3:
            self.stats['short'] += 1
            self.check(args)
            self.fail('short', got=len(payload) // 2)
        if roll < 2 * self.faults / 3 and payload:
            payload[self.rng.randrange(len(payload))] ^= 0x5A  # damaged on the way
        ses = self.check(args)
        f = ses['open']
        if not f:
            self.fail('not_open')
        if len(payload) != args['len'] or args['len'] > self.chunk_max:
            self.fail('bad_args')
        if zlib.crc32(bytes(payload)) != args['crc']:
            self.stats['damaged'] += 1
            self.fail('crc')
        off, n, written = args['off'], args['len'], len(f['buf'])
        if f['last'] == (off, n, args['crc']) and off + n == written:
            self.stats['repeats'] += 1
            return {'off': written}
        if off != written:
            self.fail('offset', at=written)
        if written + n > f['size']:
            self.fail('bad_args')
        f['buf'] += payload
        f['last'] = (off, n, args['crc'])
        return self.maybe_lose({'off': len(f['buf'])})


def cmd_selftest(args):
    assert zlib.crc32(b'123456789') == 0xCBF43926  # the value test/font_usb checks on the device side
    rng = random.Random(args.seed)
    runs = []
    for chunk_max in (4096, 1024, 128):
        dev = FakeDevice(rng, chunk_max)
        files = [('Test-Regular.ttf', bytes(rng.randrange(256) for _ in range(rng.randrange(20000, 60000)))),
                 ('Test-Bold.ttf', bytes(rng.randrange(256) for _ in range(rng.randrange(1, 9000)))),
                 (LICENSE, b'SIL Open Font License 1.1\n' * 40)]
        # A session left behind by an earlier host: install() ends it first.
        dev.call('font.begin', {'family': 'Stale', 'mode': 'replace'}, 5)
        for attempt in range(5):
            try:
                result = install(dev, 'TestFamily', files, 'Test', 'replace')
                break
            except DeviceError as e:  # a lost begin/commit reply: as a host would, look and start over
                if e.code != 'timeout' or attempt == 4:
                    raise
        card = dev.card['TestFamily']
        ok = all(card.get(n) == d for n, d in files) and len(card) == len(files)
        runs.append({'chunk_max': chunk_max, 'ok': ok, **dev.stats, 'family': result['family']})
        if not ok:
            die(f'selftest failed: chunk_max {chunk_max}: the card does not hold the files')
    out(runs, '\n'.join(f"chunk_max {r['chunk_max']:5}: ok ({r['lost']} lost replies, {r['damaged']} damaged, "
                        f"{r['short']} short, {r['repeats']} repeats answered)" for r in runs))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--port', default=os.environ.get('BOBO_PORT'))
    ap.add_argument('--json', action='store_true', help='machine-readable output')
    sub = ap.add_subparsers(dest='command', required=True)
    sub.add_parser('info')
    p = sub.add_parser('install')
    p.add_argument('files', nargs='+')
    p.add_argument('--family', required=True)
    p.add_argument('--display-name')
    p.add_argument('--mode', choices=('replace', 'add'), default='replace')
    p.add_argument('--dry-run', action='store_true', help='print what would be sent; no device')
    p = sub.add_parser('catalog')
    p.add_argument('--site', required=True, help='base URL of your font deployment')
    p = sub.add_parser('get')
    p.add_argument('family')
    p.add_argument('--site', required=True, help='base URL of your font deployment')
    p.add_argument('--dry-run', action='store_true', help='download and check only; no device')
    sub.add_parser('rm').add_argument('family')
    sub.add_parser('abort')
    p = sub.add_parser('selftest')
    p.add_argument('--seed', type=int, default=1)
    args = ap.parse_args()
    bobo.JSON_OUT = args.json
    {'info': cmd_info, 'install': cmd_install, 'catalog': cmd_catalog, 'get': cmd_get, 'rm': cmd_rm,
     'abort': cmd_abort, 'selftest': cmd_selftest}[args.command](args)


if __name__ == '__main__':
    main()
