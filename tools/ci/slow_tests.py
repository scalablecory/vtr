#!/usr/bin/env python3
"""Keeps tools/ci/inner_exclude.txt, the tests `tools/ci.sh inner` leaves out.

The inner loop (ci.sh inner) has a budget of ten minutes on this machine, so it runs the
tests that take seconds, on linux-gcc and linux-asan, and leaves the long ones (simulated
twins' scenarios, interop, QEMU) to the outer loop (ci.sh all). Which is which comes from
measured times, not from a guess: this reads the outer loop's last full ctest run of each
preset (build/ci-logs/build-test_<preset>.log) and lists every test over its preset's
limit. It does not read ctest's LastTest.log: any single-test rerun (check.py test)
overwrites that, and the inner loop's own runs leave the slow tests out.

usage: slow_tests.py [--check] [--build DIR]   (DIR: the build tree, default build/)

Without --check it rewrites the list: a test measured over the limit in any preset is
added, one measured under it in every preset that ran it is dropped, and one no preset ran
keeps its place. With --check it prints what would change and exits 1 if anything would.
A new test is in the inner loop until an outer run has measured it.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LIST = os.path.join(ROOT, 'tools', 'ci', 'inner_exclude.txt')
# Seconds a test may take and stay in the inner loop. ASan runs about three times slower
# (VTR_TEST_TIME_SCALE), so its limit is three times the plain build's.
LIMITS = {'linux-gcc': 10.0, 'linux-asan': 30.0}


def measured(build, preset):
    """{test: seconds} of the preset's last outer-loop ctest run, or None when it has none.

    A ctest progress line reads `  3/556 Test #212: name .....   Passed  242.03 sec`; a
    failed or timed-out test still took its time, so every outcome counts."""
    path = os.path.join(build, 'ci-logs', 'build-test_%s.log' % preset)
    try:
        text = open(path, errors='replace').read()
    except OSError:
        return None
    rows = re.findall(r'^ *\d+/\d+ Test +#\d+: (\S+) .*?([\d.]+) sec$', text, re.M)
    return {name: float(secs) for name, secs in rows}


def main():
    args = sys.argv[1:]
    check = '--check' in args
    build = args[args.index('--build') + 1] if '--build' in args else os.path.join(ROOT, 'build')
    old = set()
    if os.path.exists(LIST):
        old = {l.strip() for l in open(LIST) if l.strip()}
    runs = {p: measured(build, p) for p in LIMITS}
    runs = {p: m for p, m in runs.items() if m}
    if not runs:
        sys.exit('slow_tests: no ctest run of %s to measure' % ', '.join(LIMITS))
    slow = {t for p, m in runs.items() for t, s in m.items() if s > LIMITS[p]}
    ran = {t for m in runs.values() for t in m}
    new = slow | {t for t in old if t not in ran}
    for p, m in sorted(runs.items()):
        print('slow_tests: %s: %d tests measured, %d over %g s' % (
            p, len(m), sum(1 for s in m.values() if s > LIMITS[p]), LIMITS[p]))
    added, dropped = sorted(new - old), sorted(old - new)
    for t in added:
        print('  + ' + t)
    for t in dropped:
        print('  - ' + t)
    if check:
        return 1 if added or dropped else 0
    with open(LIST, 'w') as f:
        f.writelines(t + '\n' for t in sorted(new))
    print('slow_tests: %d tests left to the outer loop (%s)' % (len(new),
                                                             os.path.relpath(LIST, ROOT)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
