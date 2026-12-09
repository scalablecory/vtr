#!/usr/bin/env python3
"""Before/after end-to-end performance of the web-app compositions, as one small table.

  ab.py run NAME [--only linux-tap,uefi] [--seconds 10] [--repeat 3] [--no-build]
  ab.py diff BEFORE AFTER [--threshold 5]
  ab.py list

`run` builds the optimized compositions (linux-clang, kvm-x86_64), runs
examples/web-app/tests/perf_test.py and saves its results as build/perf/NAME.json with
the commit, machine and load average. It prints one line per composition; the full
output of the run is in build/perf/NAME.log. Run it in the background: three
compositions at the defaults take about ten minutes.

`diff` prints every measure of two saved runs side by side with the change in percent,
marking changes beyond the threshold. `run` measures under tools/perf/lock.py (waits for
load below --max-load and no builds; refuses with exit 75 after --wait seconds). A change
under about 5% between single runs is still noise; repeat a run before believing it.

Typical use: `ab.py run base`, make the change, `ab.py run change`, `ab.py diff base
change`, and put the diff table in the commit message or README.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lock  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
OUT = os.path.join(ROOT, 'build', 'perf')
PERF = os.path.join(ROOT, 'examples', 'web-app', 'tests', 'perf_test.py')

# (label, path into a composition's result, higher is better)
MEASURES = [
    ('ready s', ('ready_s',), False),
    ('wrk 1 req/s', ('wrk1', 'rps'), True),
    ('wrk 8 req/s', ('wrk8', 'rps'), True),
    ('wrk 24 req/s', ('wrk24', 'rps'), True),
    ('chargen MB/s', ('chargen_mbs',), True),
    ('discard MB/s', ('discard_mbs',), True),
]


def num(v):
    return '%.0f' % v if abs(v) >= 1000 else '%.1f' % v if abs(v) >= 10 else '%.3g' % v


def path_of(name):
    return os.path.join(OUT, name + '.json')


def get(result, keys):
    for k in keys:
        result = result.get(k) if isinstance(result, dict) else None
    return result


def git(*args):
    return subprocess.run(['git'] + list(args), cwd=ROOT, capture_output=True,
                          text=True).stdout.strip()


def cmd_run(a):
    os.makedirs(OUT, exist_ok=True)
    if a.build:
        for preset in ('linux-clang', 'kvm-x86_64'):
            st = subprocess.run([os.path.join(ROOT, 'tools', 'check.py'), 'build', '-p', preset],
                                cwd=ROOT).returncode
            if st != 0:
                return 1
    cmd = [sys.executable, PERF, '--seconds', str(a.seconds), '--repeat', str(a.repeat)]
    if a.only:
        cmd += ['--only', a.only]
    log = os.path.join(OUT, a.name + '.log')
    start = time.time()
    # Built above; measured under the machine lock, which waits for a quiet machine.
    try:
        with lock.measuring('ab.py run ' + a.name, a.max_load, a.wait) as held, \
                open(log, 'w') as f:
            st = subprocess.run(cmd, cwd=ROOT, stdout=f, stderr=subprocess.STDOUT).returncode
    except lock.Busy as e:
        print('[FAIL] perf run %s refused: %s' % (a.name, e))
        return lock.EX_TEMPFAIL
    text = open(log, errors='replace').read()
    m = re.search(r'```json\n(.*?)\n```', text, re.S)
    if st != 0 or not m:
        print('[FAIL] perf run %s (%.0f s)' % (a.name, time.time() - start))
        for line in text.strip().splitlines()[-12:]:
            print('    ' + line[:300])
        print('    log: ' + os.path.relpath(log, ROOT))
        return 1
    record = {
        'name': a.name,
        'commit': git('rev-parse', '--short', 'HEAD'),
        'dirty': bool(git('status', '--porcelain', '--untracked-files=no')),
        'date': time.strftime('%Y-%m-%d %H:%M'),
        'load': max(held['load_start'], held['load_end']),
        'seconds': a.seconds,
        'repeat': a.repeat,
        'results': json.loads(m.group(1)),
    }
    with open(path_of(a.name), 'w') as f:
        json.dump(record, f, indent=1)
    print('[ok] perf run %s (%.0f s, commit %s%s, load %.1f)' % (
        a.name, time.time() - start, record['commit'], '+dirty' if record['dirty'] else '',
        record['load']))
    for r in record['results']:
        print('    %-14s %s' % (r['kind'], ', '.join(
            '%s %s' % (label, num(get(r, keys))) for label, keys, _ in MEASURES
            if isinstance(get(r, keys), (int, float)))))
    print('    saved: ' + os.path.relpath(path_of(a.name), ROOT))
    return 0


def load(name):
    try:
        return json.load(open(path_of(name)))
    except OSError:
        sys.exit('no saved run %r (see: ab.py list)' % name)


def cmd_diff(a):
    before, after = load(a.before), load(a.after)
    for r in (before, after):
        print('%s: commit %s%s, %s, load %.1f, best of %d x %d s' % (
            r['name'], r['commit'], '+dirty' if r['dirty'] else '', r['date'], r['load'],
            r['repeat'], r['seconds']))
    print('\n| Composition | Measure | %s | %s | Change |' % (a.before, a.after))
    print('|---|---|---|---|---|')
    kinds = {r['kind']: r for r in before['results']}
    worse = 0
    for r in after['results']:
        b = kinds.get(r['kind'])
        if not b:
            continue
        for label, keys, higher_better in MEASURES:
            x, y = get(b, keys), get(r, keys)
            if not isinstance(x, (int, float)) or not isinstance(y, (int, float)) or not x:
                continue
            pct = (y - x) / x * 100
            mark = ''
            if abs(pct) >= a.threshold:
                better = (pct > 0) == higher_better
                mark = ' better' if better else ' WORSE'
                worse += not better
            print('| %s | %s | %s | %s | %+.1f%%%s |' % (r['kind'], label, num(x), num(y), pct,
                                                         mark))
    if before['load'] > 2 or after['load'] > 2:
        print('\nnote: load average above 2 during a run; repeat before drawing conclusions.')
    return 1 if worse else 0


def cmd_list(_):
    if not os.path.isdir(OUT):
        print('no saved runs')
        return 0
    for f in sorted(os.listdir(OUT)):
        if f.endswith('.json'):
            r = json.load(open(os.path.join(OUT, f)))
            print('%-20s %s  commit %s%s  %s' % (r['name'], r['date'], r['commit'],
                                                 '+dirty' if r['dirty'] else '',
                                                 ','.join(x['kind'] for x in r['results'])))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('run')
    r.add_argument('name')
    r.add_argument('--only')
    r.add_argument('--seconds', type=int, default=10)
    r.add_argument('--repeat', type=int, default=3)
    r.add_argument('--no-build', dest='build', action='store_false')
    r.add_argument('--max-load', type=float, default=1.0)
    r.add_argument('--wait', type=float, default=600)
    d = sub.add_parser('diff')
    d.add_argument('before')
    d.add_argument('after')
    d.add_argument('--threshold', type=float, default=5.0)
    sub.add_parser('list')
    a = ap.parse_args()
    return {'run': cmd_run, 'diff': cmd_diff, 'list': cmd_list}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
