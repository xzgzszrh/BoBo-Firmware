#!/usr/bin/env python3
"""A model of 阅读统计's time accounting, written apart from the firmware code, and checks of the rules.

The rules (src/reading/ReadingStatsCore.h, ReadingStats.h):
  * time runs only while book text is on screen at both ends of an interval between two main-loop
    samples (no reader menu or toolbar, no other page, never asleep);
  * each gap between activity events (a page drawn, a key, a touch, the text coming back on screen)
    contributes at most 5 minutes;
  * seconds go to the local day and hour they were read in (UTC+8 here): a day rolls over at local
    midnight; a reading session counts once on each local day it files into;
  * while the wall clock is not trusted the seconds wait with their millis() in 5-minute slots (at
    most 48; then the last one grows) and are filed back-dated once it is; seconds still waiting at a
    sleep are filed at the next trusted time, without a session of their own;
  * with no BoBo account signed in nothing is counted.

  python3 test/reading_stats/simulate_time_accounting.py                  the scenarios
  python3 ... --replay "<command running ReadingStatsTest replay>" [--traces N] [--seed S]
                                                                          and random traces through the C++ core
run_tests.py does the second after building the core.
"""
import argparse
from datetime import date, datetime, timedelta, timezone
import random
import shlex
import subprocess
import sys

CAP_MS = 5 * 60 * 1000
SLOT_MS = 5 * 60 * 1000
SLOTS = 48
TZ = timezone(timedelta(hours=8))
EPOCH_DAY = date(1970, 1, 1)


def local_epoch(y, mo, d, h=0, mi=0, s=0):
    return int(datetime(y, mo, d, h, mi, s, tzinfo=TZ).timestamp())


class Model:
    """One account on one device: what the rules file, sample by sample."""

    def __init__(self, signed_in=True):
        self.signed_in = signed_in
        self.days = {}  # date -> [seconds, sessions, hours[24]]
        self.total = 0
        self.book = 0
        self.held = 0
        self.peak_waiting = 0  # most seconds waiting for the clock at once (coverage of that path)
        self.peak_held = 0
        self._boot()

    def _boot(self):
        self.prev_ms = None
        self.prev_visible = False
        self.active_from = 0
        self.rem_ms = 0
        self.slots = []  # [start ms, seconds, session]
        self.session = 1
        self.filed = None  # (session, date) last filed

    # -- events ---------------------------------------------------------------
    def open_book(self):
        self.session += 1

    def sample(self, ms, visible, event, epoch):
        """A main-loop pass at millis() ms; epoch 0 while the clock is not trusted. Returns seconds credited."""
        if visible and not self.prev_visible:
            self.active_from = ms  # the text came on screen: a gap starts
        seconds = 0
        if visible and self.prev_visible:
            end = min(ms, self.active_from + CAP_MS)
            self.rem_ms += max(0, end - self.prev_ms)
            seconds, self.rem_ms = divmod(self.rem_ms, 1000)
        if event:
            self.active_from = ms
        self.prev_ms, self.prev_visible = ms, visible
        if not self.signed_in:
            return 0
        if seconds:
            self.total += seconds
            self.book += seconds
            if epoch:
                self._settle(ms, epoch)
                self._file(epoch, seconds, self.session)
            else:
                self._hold(ms, seconds)
        else:
            self._settle(ms, epoch)
        return seconds

    def sleep(self, ms, epoch):
        self._settle(ms, epoch)
        self.held += sum(s[1] for s in self.slots)
        self.peak_held = max(self.peak_held, self.held)
        self._boot()

    # -- filing ---------------------------------------------------------------
    def _file(self, epoch, seconds, session):
        when = datetime.fromtimestamp(epoch, TZ)
        day = self.days.setdefault(when.date(), [0, 0, [0] * 24])
        add = min(seconds, 86400 - day[0])
        new_session = session != 0 and self.filed != (session, when.date())
        if add == 0 and not new_session:
            return
        day[0] += add
        day[2][when.hour] = min(3600, day[2][when.hour] + add)
        if new_session:
            day[1] += 1
        if session:
            self.filed = (session, when.date())

    def _hold(self, ms, seconds):
        last = self.slots[-1] if self.slots else None
        if last and (len(self.slots) == SLOTS or (last[2] == self.session and ms - last[0] < SLOT_MS)):
            last[1] += seconds
        else:
            self.slots.append([ms, seconds, self.session])
        self.peak_waiting = max(self.peak_waiting, sum(s[1] for s in self.slots))

    def _settle(self, ms, epoch):
        if not epoch:
            return
        for start, seconds, session in self.slots:
            back = (ms - start) // 1000
            self._file(epoch - back if epoch > back else epoch, seconds, session)
        self.slots = []
        if self.held:
            self._file(epoch, self.held, 0)
            self.held = 0

    # -- reading it -------------------------------------------------------------
    def day(self, d):
        return self.days.get(d, [0, 0, [0] * 24])

    def snapshot(self):
        rows = {(d - EPOCH_DAY).days: (v[0], v[1], tuple(v[2])) for d, v in self.days.items()}
        return {'days': rows, 'total': self.total, 'book': self.book, 'held': self.held,
                'pending': sum(s[1] for s in self.slots)}


class Driver:
    """Samples a model the way the main loop does, and writes the same trace for the C++ replay."""

    def __init__(self, model, boot_epoch, clock_from_ms=0, start_ms=1000):
        self.m = model
        self.ms = start_ms
        self.boot_ms = start_ms
        self.boot_epoch = boot_epoch
        self.clock_from_ms = clock_from_ms
        self.visible = False
        self.trace = []

    def epoch(self):
        return self.boot_epoch + (self.ms - self.boot_ms) // 1000 if self.ms >= self.clock_from_ms else 0

    def tick(self, event=False):
        e = self.epoch()
        self.trace.append(f'T {self.ms} {int(self.visible)} {int(event)} {e}')
        return self.m.sample(self.ms, self.visible, event, e)

    def open(self):
        self.trace.append('O')
        self.m.open_book()
        self.visible = True
        self.tick(True)

    def read(self, ms, step=1000, page_every=None):
        """Book text on screen for ms, sampled every step, a page every page_every ms."""
        end = self.ms + ms
        next_page = self.ms + page_every if page_every else None
        while self.ms < end:
            self.ms = min(end, self.ms + step)
            event = next_page is not None and self.ms >= next_page
            if event:
                next_page += page_every
            self.tick(event)

    def menu(self, ms, step=1000):
        self.visible = False
        self.read(ms, step)
        self.visible = True
        self.tick(True)  # the menu closed: an input

    def sleep(self, minutes, clock_after_wake=True, start_ms=1000):
        e = self.epoch()
        self.trace.append(f'S {self.ms} {e}')
        self.m.sleep(self.ms, e)
        wall = self.boot_epoch + (self.ms - self.boot_ms) // 1000 + minutes * 60
        self.ms = self.boot_ms = start_ms
        self.boot_epoch = wall
        self.clock_from_ms = 0 if clock_after_wake else 1 << 31
        self.visible = False


def check(name, cond, detail=''):
    print(f'{"PASS" if cond else "FAIL"} {name}{": " + detail if detail else ""}', flush=True)
    if not cond:
        raise SystemExit(1)


def scenarios():
    d19, d20 = date(2026, 11, 19), date(2026, 11, 20)
    evening = local_epoch(2026, 11, 19, 21, 0)

    m = Model()
    d = Driver(m, evening)
    d.open()
    d.read(30 * 60_000, step=100, page_every=40_000)
    check('a page every 40 s for 30 min counts 30 min', m.total == 1800, f'{m.total} s')

    m = Model()
    d = Driver(m, evening)
    d.open()
    d.read(12 * 60_000)
    check('one page left for 12 min counts 5 min', m.total == 300, f'{m.total} s')

    m = Model()
    d = Driver(m, evening)
    d.open()  # event at 0
    d.read(299_000)
    d.tick(True)  # 4:59
    d.read(301_000)
    d.tick(True)  # 10:00
    d.read(300_000)
    check('each gap counts at most 5 min (0, 4:59, 10:00 to 15:00)', m.total == 899, f'{m.total} s')

    m = Model()
    d = Driver(m, evening)
    d.open()
    d.read(10 * 60_000, page_every=30_000)
    d.menu(3 * 60_000)
    d.read(10 * 60_000, page_every=30_000)
    check('3 min in the toolbar are not counted', m.total == 1200, f'{m.total} s')

    # A second is filed at the sample that ends it: the first one ends at 23:50:00.
    m = Model()
    d = Driver(m, local_epoch(2026, 11, 19, 23, 49, 59))
    d.open()
    d.read(30 * 60_000, page_every=60_000)
    a, b = m.day(d19), m.day(d20)
    check('23:50 to 00:20 splits at local midnight', a[0] == 600 and b[0] == 1200 and a[2][23] == 600 and b[2][0] == 1200,
          f'19th {a[0]} s (23 h {a[2][23]}), 20th {b[0]} s (0 h {b[2][0]})')
    check('the session counts once on each day', a[1] == 1 and b[1] == 1, f'{a[1]}, {b[1]}')

    m = Model()
    d = Driver(m, local_epoch(2026, 11, 19, 23, 50), clock_from_ms=1000 + 25 * 60_000)
    d.open()
    d.read(20 * 60_000, page_every=60_000)
    held = sum(s[1] for s in m.slots)
    check('no trusted clock: the seconds wait', held == 1200 and not m.days, f'{held} s waiting')
    d.visible = False
    d.read(10 * 60_000)  # the reader closed; the clock arrives at 00:15
    a, b = m.day(d19), m.day(d20)
    check('filed back-dated once the clock is trusted', a[0] == 600 and b[0] == 600 and a[2][23] == 600 and b[2][0] == 600,
          f'19th {a[0]} s, 20th {b[0]} s')

    m = Model()
    d = Driver(m, local_epoch(2026, 11, 20, 7, 0), clock_from_ms=1 << 31)
    d.open()
    d.read(15 * 60_000, page_every=60_000)
    d.sleep(60, clock_after_wake=True)
    check('still no clock at the sleep: kept as held', m.held == 900 and not m.days, f'held {m.held}')
    d.read(2000)  # the next boot, clock restored: filed at 08:15
    c = m.day(d20)
    check('held seconds filed at the next trusted time, no session', c[0] == 900 and c[2][8] == 900 and c[1] == 0,
          f'{c[0]} s at 8 h {c[2][8]}, sessions {c[1]}')

    m = Model(signed_in=False)
    d = Driver(m, evening)
    d.open()
    d.read(20 * 60_000, page_every=30_000)
    check('signed out: nothing counted', m.total == 0 and not m.days)

    m = Model()
    d = Driver(m, evening)
    d.open()
    d.read(10 * 60_000, page_every=30_000)
    d.read(2 * 60_000)  # idle 2 min, then the lock
    d.sleep(45)
    d.open()
    d.read(60_000, page_every=30_000)
    c = m.day(d19)
    check('the lock ends the time; the next open starts a new session', m.total == 780 and c[1] == 2,
          f'{m.total} s, {c[1]} sessions')


def random_trace(rng):
    """Evenings of reading: page gaps from seconds to beyond the cap, menus, loop stalls, sleeps, a clock
    that may come late, readings over midnight."""
    m = Model()
    start = local_epoch(2026, 11, 19, rng.choice([8, 13, 22, 23]), rng.randint(0, 59), rng.randint(0, 59))
    late = rng.random() < 0.4
    d = Driver(m, start, clock_from_ms=rng.randint(0, 40 * 60_000) if late else 0, start_ms=rng.randint(1000, 9000))
    for boot in range(rng.randint(1, 4)):
        for _ in range(rng.randint(1, 3)):
            d.open()
            end = d.ms + rng.randint(2, 70) * 60_000
            while d.ms < end:
                r = rng.random()
                if r < 0.04:
                    d.menu(rng.randint(2, 200) * 1000, step=rng.randint(300, 1500))
                    continue
                gap = rng.choice([rng.randint(3, 60), rng.randint(30, 200), rng.randint(250, 480)]) * 1000
                gap += rng.randint(0, 999)
                target = d.ms + gap
                while d.ms < target:
                    d.ms = min(target, d.ms + rng.choice([rng.randint(10, 120), rng.randint(200, 1200), rng.randint(1500, 4000)]))
                    d.tick(False)
                d.tick(True)  # a page
            d.visible = False
            d.read(rng.randint(1, 30) * 1000, step=rng.randint(200, 2000))
        d.sleep(rng.randint(1, 600), clock_after_wake=rng.random() < 0.8, start_ms=rng.randint(1000, 9000))
    d.read(3000)
    return d.trace, m.snapshot(), (m.peak_waiting, m.peak_held)


def parse(out):
    snap = {'days': {}}
    for line in out.splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == 'D':
            v = list(map(int, parts[1:]))
            snap['days'][v[0]] = (v[1], v[2], tuple(v[3:27]))
        else:
            snap[parts[0].lower()] = int(parts[1])
    return snap


def differential(command, traces, seed):
    rng = random.Random(seed)
    lines = samples = waited = held = midnight = 0
    for i in range(traces):
        trace, expect, (peak_waiting, peak_held) = random_trace(rng)
        waited += peak_waiting > 0
        held += peak_held > 0
        midnight += len(expect['days']) > 1
        lines += len(trace)
        samples += sum(1 for t in trace if t[0] == 'T')
        out = subprocess.run(command, input='\n'.join(trace) + '\n', capture_output=True, text=True, encoding='utf-8',
                             errors='replace', timeout=120)
        if out.returncode:
            print(out.stdout, out.stderr)
            raise SystemExit(f'replay failed on trace {i}')
        got = parse(out.stdout)
        if got != expect:
            days = sorted(set(got['days']) | set(expect['days']))
            for day in days:
                if got['days'].get(day) != expect['days'].get(day):
                    print(f'day {day}: core {got["days"].get(day)}\n        model {expect["days"].get(day)}')
            for key in ('total', 'book', 'held', 'pending'):
                if got.get(key) != expect.get(key):
                    print(f'{key}: core {got.get(key)} model {expect.get(key)}')
            raise SystemExit(f'FAIL trace {i} (seed {seed}): the core and the model disagree')
        reads = sum(v[0] for v in expect['days'].values())
        print(f'PASS trace {i:2d}: {len(trace):6d} lines, {len(expect["days"])} days, {reads:5d} s filed, '
              f'up to {peak_waiting} s waited for the clock, {peak_held} s held over a sleep; '
              f'left: held {expect["held"]}, waiting {expect["pending"]}', flush=True)
    print(f'{traces} random traces ({samples} samples) agree with the C++ core: {midnight} span local '
          f'midnight, {waited} read without a trusted clock, {held} slept before it came', flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--replay', help='command line that runs ReadingStatsTest replay')
    parser.add_argument('--traces', type=int, default=40)
    parser.add_argument('--seed', type=int, default=20261119)
    args = parser.parse_args()
    scenarios()
    print('model scenarios passed', flush=True)
    if args.replay:
        differential(shlex.split(args.replay, posix=(sys.platform != 'win32')), args.traces, args.seed)


if __name__ == '__main__':
    main()
