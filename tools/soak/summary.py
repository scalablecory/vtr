#!/usr/bin/env python3
"""Reduce a soak run (or any serial log with the image's counter dumps) to a screenful.

  summary.py [DIR | SERIAL_LOG] [--all] [--since HOURS]

DIR is a soak_test.py output directory (default: the newest under build/soak/); it reads
serial.log, and events.log and summary.txt when present. The image prints every 30 s
"vtr.dump", "<group>.<name> <value>" lines and "vtr.uptime_ms <ms>". The report:

  - span: number of dumps and the uptime they cover; panics and exceptions in the log
  - gauges (free buffers per pool, connections, live tasks): first, last, minimum and
    maximum; a gauge whose minimum over the last quarter of the run is below its minimum
    over the first quarter is marked LEAK? (it never came back to where it started)
  - trouble counters (names containing fail, drop, error, bad, full, timeout, reject,
    stall, reset, malformed, lost, exhaust): the ones that grew, with growth and rate per
    hour
  - with --all, every counter that changed
  - the last lines of events.log that record a failure, and summary.txt

Use this instead of reading serial.log or samples.tsv. The exit status is 1 if the log
holds a panic or exception or a gauge is marked.
"""
import argparse
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
TROUBLE = re.compile(r'fail|drop|error|bad|full|timeout|reject|stall|reset|malformed|lost|'
                     r'exhaust')
# Logs from before telemetry format 1 do not mark gauges: these names are guessed then.
GAUGE = re.compile(r'\.available$|^tcp\.connections$|^http\.active$|^exec\.live_tasks$|'
                   r'^exec\.armed_timers$')
# Names a dump marked as gauges (telemetry format 1 and 2: "<name> <value> gauge").
GAUGES = set()


def is_gauge(name):
    return name in GAUGES if GAUGES else bool(GAUGE.search(name))


def dumps(text):
    """[{name: value, 'uptime_ms': ms}] for each complete dump, in order."""
    out = []
    for block in re.finditer(r'^vtr\.dump\n(.*?)^vtr\.uptime_ms (\d+)', text, re.S | re.M):
        vals = {}
        # Telemetry text format 1: names of [a-z0-9_.] (an uppercase letter is written as
        # `_`), so a name may start with a digit or `_`.
        # Format 2 adds " peak" (a high-water mark: shown with the counters, it only grows).
        for k, v, g in re.findall(r'^([a-z0-9_][a-z0-9_.]*) (\d+)( gauge| peak)?$',
                                  block.group(1), re.M):
            vals[k] = int(v)
            if g == ' gauge':
                GAUGES.add(k)
        vals['uptime_ms'] = int(block.group(2))
        out.append(vals)
    return out


def newest_dir():
    base = os.path.join(ROOT, 'build', 'soak')
    dirs = [os.path.join(base, d) for d in os.listdir(base)] if os.path.isdir(base) else []
    dirs = [d for d in dirs if os.path.isfile(os.path.join(d, 'serial.log'))]
    return max(dirs, key=os.path.getmtime) if dirs else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('path', nargs='?')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--since', type=float, help='only dumps from this uptime (hours) on')
    a = ap.parse_args()
    path = a.path or newest_dir()
    if not path:
        sys.exit('no soak directory under build/soak; give a directory or a serial log')
    directory = path if os.path.isdir(path) else None
    serial = os.path.join(path, 'serial.log') if directory else path
    text = open(serial, errors='replace').read()
    ds = dumps(text)
    if a.since is not None:
        ds = [d for d in ds if d['uptime_ms'] >= a.since * 3.6e6]
    print(os.path.relpath(serial, ROOT) if serial.startswith(ROOT) else serial)
    fatal = [l for l in text.splitlines() if re.search(r'vtr panic|vtr exception', l)]
    for l in fatal[:5]:
        print('FATAL: ' + l.strip()[:200])
    if len(ds) < 2:
        print('%d complete dump(s): nothing to compare' % len(ds))
        return 1 if fatal else 0
    first, last = ds[0], ds[-1]
    hours = (last['uptime_ms'] - first['uptime_ms']) / 3.6e6
    print('%d dumps, uptime %.2f h to %.2f h (%.2f h)' % (
        len(ds), first['uptime_ms'] / 3.6e6, last['uptime_ms'] / 3.6e6, hours))
    names = [n for n in first if n != 'uptime_ms' and n in last]
    quarter = max(1, len(ds) // 4)
    marked = 0

    print('\ngauges                        first     last      min      max')
    for n in names:
        if not is_gauge(n):
            continue
        series = [d[n] for d in ds if n in d]
        # Free buffers leak downwards; connections, tasks and timers leak upwards.
        if n.endswith('.available'):
            leak = min(series[-quarter:]) < min(series[:quarter])
        else:
            leak = min(series[-quarter:]) > max(series[:quarter])
        marked += leak
        print('  %-26s %7d  %7d  %7d  %7d%s' % (n, series[0], series[-1], min(series),
                                                max(series), '  LEAK?' if leak else ''))

    def changed(pick):
        rows = []
        for n in names:
            if is_gauge(n) or not pick(n):
                continue
            delta = last[n] - first[n]
            if delta:
                rows.append((n, first[n], last[n], delta, delta / hours if hours else 0))
        return rows

    rows = changed(lambda n: TROUBLE.search(n))
    print('\ntrouble counters that grew%s' % ('' if rows else ': none'))
    for n, x, y, d, rate in rows:
        print('  %-30s %10d -> %-10d %+d (%.1f/h)' % (n, x, y, d, rate))
    if a.all:
        print('\nother counters that changed')
        for n, x, y, d, rate in changed(lambda n: not TROUBLE.search(n)):
            print('  %-30s %10d -> %-10d %+d (%.1f/h)' % (n, x, y, d, rate))

    if directory:
        ev = os.path.join(directory, 'events.log')
        if os.path.isfile(ev):
            bad = [l.strip() for l in open(ev, errors='replace')
                   if re.search(r'fail|error|timeout', l, re.I)]
            print('\nevents.log: %d failure line(s)' % len(bad))
            for l in bad[-5:]:
                print('  ' + l[:200])
        sm = os.path.join(directory, 'summary.txt')
        if os.path.isfile(sm):
            print('\nsummary.txt')
            for l in open(sm, errors='replace').read().strip().splitlines()[-8:]:
                print('  ' + l[:200])
    return 1 if fatal or marked else 0


if __name__ == '__main__':
    sys.exit(main())
