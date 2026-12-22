#!/usr/bin/env python3
"""Measures the general heap beside the allocators this machine has (decision 0206) and
prints one markdown table a workload, a column an allocator.

Runs build/PRESET/vtr/gheap-linux/gheap_compare once for each allocator, workload and round,
a process each and every allocator in turn within a round, so that a change of the machine's
load meets all of them. A cell is the median of the rounds; a cell whose rounds differ by more
than a quarter of it, from the least to the greatest, is marked with ~. The allocators that are
not installed have no column.

Takes the machine lock itself (tools/perf/lock.py). Build first:

    tools/check.py build -p linux-clang gheap_compare
    hal/linux/gheap-linux/benchmarks/compare.py --rounds 5
"""
import argparse
import os
import pathlib
import re
import statistics
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / 'tools' / 'perf'))
import lock  # noqa: E402

LINE = re.compile(r'^(.+): (-?[\d.]+) (\S*)$')


def pairs(program):
    """[(allocator, workload)] this machine can run, in the program's order."""
    out = subprocess.run([str(program), '--list'], capture_output=True, text=True, check=True)
    for line in out.stderr.splitlines():
        print('# %s' % line)
    return [tuple(line.split()) for line in out.stdout.splitlines()]


def measure(program, todo, rounds, load):
    """{(workload, metric, unit): {allocator: [value of each round]}}, in first-seen order."""
    found = {}
    for _ in range(rounds):
        for name, workload in sorted(todo, key=lambda pair: pair[1]):
            load.append(os.getloadavg()[0])
            out = subprocess.run([str(program), '--allocator', name, '--workload', workload],
                                 capture_output=True, text=True, check=True).stdout
            for line in out.splitlines():
                match = LINE.match(line)
                if match:
                    key = (workload, match.group(1), match.group(3))
                    found.setdefault(key, {}).setdefault(name, []).append(float(match.group(2)))
    return found


def cell(values, unit):
    """The median, marked when the rounds do not agree."""
    if not values:
        return '-'
    middle = statistics.median(values)
    apart = max(values) - min(values) > abs(middle) / 4
    return '%.*f%s' % (0 if unit == 'MiB' else 1 if unit else 3, middle, '~' if apart else '')


def tables(found, allocators, workloads):
    lines = []
    for workload in workloads:
        rows = [(key, cells) for key, cells in found.items() if key[0] == workload]
        shown = [name for name in allocators if any(name in cells for _, cells in rows)]
        lines += ['', '| %s | %s |' % (workload, ' | '.join(shown)),
                  '|---|%s' % ('---|' * len(shown))]
        for (_, metric, unit), cells in rows:
            lines.append('| %s%s | %s |' % (metric, ', ' + unit if unit else '', ' | '.join(
                cell(cells.get(name), unit) for name in shown)))
    return lines


def machine():
    with open('/proc/cpuinfo') as info:
        model = next((line.split(':', 1)[1].strip() for line in info
                      if line.startswith('model name')), 'unknown')
    with open('/sys/kernel/mm/transparent_hugepage/enabled') as setting:
        huge = setting.read().strip()
    return ['# cpu: %s, %d hardware threads' % (model, os.cpu_count()),
            '# kernel: %s' % os.uname().release, '# transparent huge pages: %s' % huge]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--preset', default='linux-clang')
    ap.add_argument('--rounds', type=int, default=5)
    ap.add_argument('--workload', action='append', help='only this one (repeatable)')
    ap.add_argument('--max-load', type=float, default=1.0)
    ap.add_argument('--wait', type=float, default=600)
    a = ap.parse_args(argv)
    program = ROOT / 'build' / a.preset / 'vtr' / 'gheap-linux' / 'gheap_compare'
    if not program.is_file():
        sys.exit('not built: %s (tools/check.py build -p %s gheap_compare)' % (program, a.preset))
    todo = [pair for pair in pairs(program) if not a.workload or pair[1] in a.workload]
    if not todo:
        sys.exit('no such workload: %s' % ', '.join(a.workload))
    load = []
    try:
        with lock.measuring('gheap_compare', a.max_load, a.wait):
            found = measure(program, todo, a.rounds, load)
    except lock.Busy as busy:
        print('[lock] refused: %s' % busy, file=sys.stderr)
        return lock.EX_TEMPFAIL
    print('\n'.join(machine()))
    print('# median of %d rounds; ~: they differ by more than a quarter' % a.rounds)
    print('# 1-minute load average, this program included: %.2f to %.2f' % (min(load), max(load)))
    order = dict.fromkeys(name for name, _ in todo)
    print('\n'.join(tables(found, list(order), list(dict.fromkeys(w for _, w in todo)))))
    return 0


if __name__ == '__main__':
    sys.exit(main())
