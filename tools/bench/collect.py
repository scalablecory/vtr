#!/usr/bin/env python3
"""Runs benchmark binaries several times and prints the fastest ns/op of each benchmark as
a markdown table, with the machine and its load. Each binary already reports the median
of its own repeated runs (`--repeat`, default 5; `--cpu K` pins it, `--filter TEXT`
selects benchmarks: tools/bench/include/vtr/bench/bench.hpp); the minimum over binary
runs filters out most of the noise of a shared machine; the load average says how shared
it was.

    tools/bench/collect.py                       # every *_bench in build/linux-clang
    tools/bench/collect.py --runs 7 tcp_bench http_bench
"""
import argparse
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
LINE = re.compile(r'^(.*?)\s+(\d+) iters\s+([\d.]+) ns/op$')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('benches', nargs='*', help='benchmark names (default: all)')
    ap.add_argument('--preset', default='linux-clang')
    ap.add_argument('--runs', type=int, default=5)
    a = ap.parse_args()
    build = ROOT / 'build' / a.preset / 'vtr'
    found = sorted(p for p in build.glob('*/*_bench') if p.is_file() and os.access(p, os.X_OK))
    if a.benches:
        found = [p for p in found if p.name in a.benches]
    if not found:
        sys.exit('no benchmark binaries under %s (build the preset first)' % build)
    header = None
    best = {}
    order = []
    load = []
    for p in found:
        for _ in range(a.runs):
            load.append(os.getloadavg()[0])
            out = subprocess.run([str(p)], capture_output=True, text=True, check=True).stdout
            if header is None:
                header = [l for l in out.splitlines() if l.startswith('#')]
            for line in out.splitlines():
                m = LINE.match(line.strip())
                if not m:
                    continue
                name, ns = m.group(1).strip(), float(m.group(3))
                if name not in best:
                    order.append((p.name, name))
                    best[name] = ns
                else:
                    best[name] = min(best[name], ns)
    for h in header or []:
        print(h)
    print('# runs: %d, fastest kept; 1-minute load average %.1f to %.1f on %d hardware threads'
          % (a.runs, min(load), max(load), os.cpu_count()))
    print()
    print('| Binary | Benchmark | ns/op |')
    print('|---|---|---|')
    for binary, name in order:
        print('| `%s` | %s | %.1f |' % (binary, name, best[name]))


if __name__ == '__main__':
    main()
