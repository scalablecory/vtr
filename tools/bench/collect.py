#!/usr/bin/env python3
"""Runs benchmark binaries several times and prints the fastest ns/op of each benchmark as
a markdown table, with the machine and its load. Each binary already reports the median
of its own repeated runs (tools/bench/include/vtr/bench/bench.hpp); the minimum over
binary runs filters out residual noise. Results are keyed by binary and benchmark: two
binaries of one name (a saved base copy beside the new build) stay two rows.

`--filter TEXT` measures only the benchmarks whose name holds TEXT, and only the binaries
that have one. Before it takes the lock it names every binary that is not built, and
refuses a TEXT that selects nothing.

`--ab A B` compares two binaries (names under the build tree, or paths): their runs
alternate, so a load change hits both, and the table holds A's and B's ns/op and B/A per
benchmark either reports. `--ab-rev REV BENCH` compares BENCH at REV (A, built from REV's
sources by `check.py build --at` before the measurement starts) with this tree's (B).

Measurement happens under the machine lock (tools/perf/lock.py): it waits for the load
to drop below --max-load with no build running, and refuses (exit 75) after --wait
seconds rather than measuring a busy machine. Build the preset before calling it.

    tools/bench/collect.py                       # every *_bench in build/linux-clang
    tools/bench/collect.py --runs 7 tcp_bench http_bench
    tools/bench/collect.py build/base/json_bench json_bench   # a path and a name
    tools/bench/collect.py --ab build/base/json_bench json_bench
    tools/bench/collect.py --ab-rev main json_bench
"""
import argparse
import os
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / 'tools' / 'perf'), str(ROOT / 'tools')]
import build_at  # noqa: E402
import lock  # noqa: E402

LINE = re.compile(r'^(.*?)\s+(\d+) iters\s+([\d.]+) ns/op$')


def parse(out):
    """[(benchmark, ns/op)] from one binary run's output."""
    found = []
    for line in out.splitlines():
        m = LINE.match(line.strip())
        if m:
            found.append((m.group(1).strip(), float(m.group(3))))
    return found


def resolve(args, build):
    """[(label, path)] for the binaries named: a word holding '/' is a path, others are
    names under `build`; with no names, every *_bench there. A Windows preset's end in
    `.exe`, which a name leaves out. Exits on one not found."""
    built = sorted(p for pattern in ('*/*_bench', '*/*_bench.exe') for p in build.glob(pattern)
                   if p.is_file() and os.access(p, os.X_OK))
    if not args:
        if not built:
            sys.exit('no benchmark binaries under %s (build the preset first)' % build)
        return [(p.name.removesuffix('.exe'), p) for p in built]
    out, missing = [], []
    for arg in args:
        if '/' in arg:
            p = pathlib.Path(arg)
            if p.is_file() and os.access(p, os.X_OK):
                out.append((arg, p))
            else:
                missing.append(arg)
            continue
        hits = [p for p in built if p.name.removesuffix('.exe') == arg]
        if hits:
            out.extend((arg, p) for p in hits)
        else:
            missing.append(arg)
    if missing:
        sys.exit('not built under %s: %s' % (build, ', '.join(missing)))
    labels = [label for label, _ in out]
    if len(set(labels)) != len(labels):  # one name built twice: tell them apart by path
        out = [(str(p) if labels.count(label) > 1 else label, p) for label, p in out]
    return out


def has(path, text):
    """Whether the binary has a benchmark whose name holds `text` (a run of 0 iterations)."""
    out = subprocess.run([str(path), '--iterations', '0', '--filter', text],
                         capture_output=True, text=True, check=True).stdout
    return bool(parse(out))


def measure(binaries, runs, env, load, options=()):
    """Runs each binary `runs` times with `options`, alternating between them; returns
    (header lines, {(label, benchmark): fastest ns/op}, the keys in first-seen order)."""
    header, best, order = None, {}, []
    for _ in range(runs):
        for label, p in binaries:
            load.append(os.getloadavg()[0])
            out = subprocess.run([str(p), *options], capture_output=True, text=True, check=True,
                                 env=env).stdout
            if header is None:
                header = [line for line in out.splitlines()
                          if line.startswith('#') and 'load average' not in line]
            for name, ns in parse(out):
                key = (label, name)
                if key not in best:
                    order.append(key)
                    best[key] = ns
                else:
                    best[key] = min(best[key], ns)
    return header or [], best, order


def table(best, order):
    lines = ['| Binary | Benchmark | ns/op |', '|---|---|---|']
    lines += ['| `%s` | %s | %.1f |' % (label, name, best[(label, name)])
              for label, name in order]
    return lines


def ab_table(best, order, a, b):
    """Rows for each benchmark of A or B: both columns and B/A ('-' where one lacks it)."""
    names = []
    for _, name in order:
        if name not in names:
            names.append(name)
    lines = ['A: `%s`, B: `%s`' % (a, b), '',
             '| Benchmark | A ns/op | B ns/op | B/A |', '|---|---|---|---|']
    for name in names:
        x, y = best.get((a, name)), best.get((b, name))
        ratio = '%.3f' % (y / x) if x and y is not None else '-'
        lines.append('| %s | %s | %s | %s |' % (
            name, '-' if x is None else '%.1f' % x, '-' if y is None else '%.1f' % y, ratio))
    return lines


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('benches', nargs='*', help='benchmark names or paths (default: all)')
    ap.add_argument('--ab', nargs=2, metavar=('A', 'B'),
                    help='compare two binaries: both columns and B/A')
    ap.add_argument('--ab-rev', nargs=2, metavar=('REV', 'BENCH'),
                    help="compare a benchmark built from REV's sources (A) with this tree's (B)")
    ap.add_argument('--filter', metavar='TEXT', help='only benchmarks whose name holds TEXT')
    ap.add_argument('--preset', default='linux-clang')
    ap.add_argument('--runs', type=int, default=5)
    ap.add_argument('--max-load', type=float, default=1.0)
    ap.add_argument('--wait', type=float, default=600)
    a = ap.parse_args(argv)
    if (a.ab or a.ab_rev) and a.benches or a.ab and a.ab_rev:
        sys.exit('collect.py: --ab and --ab-rev take their two binaries; name no others')
    build = ROOT / 'build' / a.preset / 'vtr'
    with tempfile.TemporaryDirectory(prefix='collect-rev.') as old:
        if not a.ab_rev:
            return collect(a, build)
        rev, bench = a.ab_rev
        found = resolve([bench], build)
        if len(found) != 1:
            sys.exit('collect.py: --ab-rev needs one binary; %s names %d' % (bench, len(found)))
        before = build_at.program(rev, a.preset, found[0][1].name, old, str(ROOT))
        return collect(a, build, [('%s at %s' % (bench, rev), before), (bench, found[0][1])])


def collect(a, build, pair=None):
    """Measures and prints what the options `a` name: a pair's columns when there is one
    (`pair`, or --ab's two), else a table."""
    binaries = pair or resolve(a.ab or a.benches, build)
    if a.ab and (len(binaries) != 2 or binaries[0][0] == binaries[1][0]):
        sys.exit('collect.py: --ab needs two different binaries; %s name %d'
                 % (' and '.join(a.ab), len({lb for lb, _ in binaries})))
    compared = [label for label, _ in binaries]
    if a.filter:
        binaries = [(label, p) for label, p in binaries if has(p, a.filter)]
        if not binaries:
            sys.exit('collect.py: no benchmark of %s holds %r' % (', '.join(compared), a.filter))
    load = []
    try:
        with lock.measuring('collect.py ' + ' '.join(lb for lb, _ in binaries)[:100],
                            a.max_load, a.wait) as held:
            env = dict(os.environ, VTR_PERF_LOCK='held, load %.2f at start' % held['load_start'])
            header, best, order = measure(binaries, a.runs, env, load,
                                          ['--filter', a.filter] if a.filter else [])
    except lock.Busy as e:
        print('[lock] refused: %s' % e, file=sys.stderr)
        return lock.EX_TEMPFAIL
    for h in header:
        print(h)
    print('# runs: %d, fastest kept; 1-minute load average %.2f to %.2f on %d hardware threads'
          % (a.runs, min(load), max(load), os.cpu_count()))
    print()
    rows = (ab_table(best, order, *compared) if a.ab or pair
            else table(best, order))
    print('\n'.join(rows))
    return 0


if __name__ == '__main__':
    sys.exit(main())
