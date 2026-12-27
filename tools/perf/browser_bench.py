#!/usr/bin/env python3
"""A benchmark's numbers as a program and as a WebAssembly module in a browser, side by side.

    browser_bench.py NAME [--filter TEXT] [--repeat N] [--quick] [--no-build]

NAME is a `vtr_benchmark` on linux-clang that is a `vtr_browser_benchmark` on the preset wasm too
(raster_bench). Builds both, runs the one and then the other, and prints a row for each benchmark:
nanoseconds for one operation native and in the browser, and how many times longer that takes.
--quick is a smoke run, whose numbers mean nothing. Run it through tools/perf/lock.py for numbers
that are to be believed.

The browser is the one of tools/browser/run_page.py, its clock performance.now(), and the page
tools/bench/page/bench.html. A browser compiles a module twice, quickly at first and then well: the
page's counting up to a tenth of a second is the time for that.

Exit: 0; 1 when a build or a run failed, or the two have other benchmarks; 77 without a browser.
Tests: tools/tests/test_browser_bench.py; mutations: tools/tests/browser_bench_mutations.json."""
import argparse
import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import urlencode

ROOT = Path(__file__).resolve().parents[2]
NO_BROWSER = 77  # run_page.py's
LINE = re.compile(r'^(\S.*?) +(\d+) iters +([\d.]+) ns/op$')


def times(text):
    """{name: nanoseconds} of what bench.hpp or bench.html said."""
    return {m[1]: float(m[3]) for m in map(LINE.match, text.splitlines()) if m}


def table(native, browser):
    """The lines that put two such side by side."""
    wide = max(len(name) for name in native)
    lines = ['%-*s %14s %14s %7s' % (wide, 'ns/op', 'native', 'browser', 'ratio')]
    for name, one in native.items():
        ratio = '%7.2f' % (browser[name] / one) if one else '%7s' % '-'
        lines.append('%-*s %14.0f %14.0f %s' % (wide, name, one, browser[name], ratio))
    return lines


def only_in_one(native, browser):
    """What to say when the two have other benchmarks, or none; None when they have the same."""
    if not native and not browser:
        return 'no benchmark has that name'
    other = sorted(set(native) ^ set(browser))
    return 'only native or only in the browser: %s' % ', '.join(other) if other else None


def find(preset, name):
    """The one file of that name in a preset's build."""
    found = [p for p in (ROOT / 'build' / preset / 'vtr').rglob(name) if p.is_file()]
    if len(found) != 1:
        sys.exit('browser_bench: %d files are named %s in build/%s' % (len(found), name, preset))
    return found[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('name', metavar='NAME')
    ap.add_argument('--filter', default='', metavar='TEXT')
    ap.add_argument('--repeat', type=int, default=5, metavar='N')
    ap.add_argument('--quick', action='store_true')
    ap.add_argument('--no-build', dest='build', action='store_false')
    args = ap.parse_args()
    both = {'linux-clang': args.name, 'wasm': args.name + '_browser'}
    for preset, target in both.items() if args.build else ():
        if subprocess.run([sys.executable, str(ROOT / 'tools/check.py'), 'build', '-p', preset,
                           target]).returncode:
            return 1
    program, module = find('linux-clang', args.name), find('wasm', args.name + '_browser.wasm')
    asked = {'repeat': args.repeat, 'filter': args.filter, **({'quick': ''} if args.quick else {})}
    native = subprocess.run([str(program), '--repeat', str(args.repeat), '--filter', args.filter,
                             *(['--quick'] if args.quick else [])], capture_output=True, text=True)
    print('\n'.join(line for line in native.stdout.splitlines() if line.startswith('#')))
    if native.returncode:
        print(native.stderr, end='')
        return 1
    page = subprocess.run(
        [sys.executable, str(ROOT / 'tools/browser/run_page.py'), '--timeout', '900',
         '--mount', '/', str(ROOT / 'tools/bench/page'),
         '--mount', '/module.js', str(ROOT / 'hal/wasm/page/module.js'),
         '--mount', '/bench.wasm', str(module), 'bench.html?' + urlencode(asked)],
        capture_output=True, text=True)
    if page.returncode:
        print(page.stdout + page.stderr, end='')
        return NO_BROWSER if page.returncode == NO_BROWSER else 1
    one, other = times(native.stdout), times(page.stdout)
    wrong = only_in_one(one, other)
    print(wrong or '\n'.join(table(one, other)))
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
