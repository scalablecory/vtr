#!/usr/bin/env python3
"""A benchmark's numbers as a program and as a WebAssembly module in a browser, side by side; or
those of two builds of one module.

    browser_bench.py NAME [--filter TEXT] [--repeat N] [--quick] [--no-build]
    browser_bench.py --ab OLD NEW [--filter TEXT] [--repeat N] [--quick] [--no-build]

NAME is a `vtr_benchmark` on linux-clang that is a `vtr_browser_benchmark` on the preset wasm too
(raster_bench). Builds both, runs the one and then the other, and prints a row for each benchmark:
nanoseconds for one operation native and in the browser, and how many times longer that takes.
--quick is a smoke run, whose numbers mean nothing. Run it through tools/perf/lock.py for numbers
that are to be believed.

--ab loads two modules into one page and times each of their benchmarks in turn, old, new, new,
old: the median of the N runs of each, its spread (from the fastest to the slowest, in percent of
the median) and new over old. "~" after that says that the two overlap: the slowest of the faster
one took longer than the fastest of the slower one, so another run may say the opposite. OLD and
NEW are .wasm files, or a NAME, which is built. The module of a revision, and then the comparison:

    check.py build -p wasm --at REV --out /tmp/old raster_bench_browser
    browser_bench.py --ab /tmp/old/raster_bench_browser.wasm raster_bench

The browser is the one of tools/browser/run_page.py, its clock performance.now(), and the page
tools/bench/page/bench.html. A browser compiles a module twice, quickly at first and then well: the
page's counting up to a tenth of a second is the time for that.

Exit: 0; 1 when a build or a run failed, the program and the module have other benchmarks, or the
two modules none in common; 77 without a browser.
Tests: tools/tests/test_browser_bench.py; mutations: tools/tests/browser_bench_mutations.json."""
import argparse
import re
import statistics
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


def runs(text):
    """({name: [nanoseconds]} of the old module, that of the new one) of what bench.html?ab said."""
    both = {'old': {}, 'new': {}}
    for words in (line.split('\t') for line in text.splitlines()):
        if len(words) == 3 and words[0] in both:
            both[words[0]][words[1]] = [float(one) for one in words[2].split()]
    return both['old'], both['new']


def table(native, browser):
    """The lines that put two such side by side."""
    wide = max(len(name) for name in native)
    lines = ['%-*s %14s %14s %7s' % (wide, 'ns/op', 'native', 'browser', 'ratio')]
    for name, one in native.items():
        ratio = '%7.2f' % (browser[name] / one) if one else '%7s' % '-'
        lines.append('%-*s %14.0f %14.0f %s' % (wide, name, one, browser[name], ratio))
    return lines


def ab_table(old, new):
    """The lines that compare the runs of two modules, for the benchmarks of `old`."""
    wide = max(len(name) for name in old)
    lines = ['%-*s %14s %7s %14s %7s %7s' % (
        wide, 'ns/op', 'old', 'spread', 'new', 'spread', 'new/old')]
    for name, one in old.items():
        other = new[name]
        row = '%-*s' % (wide, name)
        for each in (one, other):
            middle = statistics.median(each)
            spread = '%.1f%%' % (100 * (max(each) - min(each)) / middle) if middle else '-'
            row += ' %14.1f %7s' % (middle, spread)
        before = statistics.median(one)
        row += ' %7.3f' % (statistics.median(other) / before) if before else ' %7s' % '-'
        if max(one) >= min(other) and max(other) >= min(one):
            row += ' ~'
        lines.append(row)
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


def build(preset, target):
    """Whether check.py built it."""
    return subprocess.run([sys.executable, str(ROOT / 'tools/check.py'), 'build', '-p', preset,
                           target]).returncode == 0


def module_of(word, build_it):
    """The module that OLD or NEW names: a file, or a benchmark's, built; None when that failed."""
    if word.endswith('.wasm'):
        if not Path(word).is_file():
            sys.exit('browser_bench: no such file: %s' % word)
        return Path(word).resolve()
    if build_it and not build('wasm', word + '_browser'):
        return None
    return find('wasm', word + '_browser.wasm')


def in_browser(modules, asked):
    """(exit status, what the page said) of bench.html with `modules`, {address: file}."""
    page = subprocess.run(
        [sys.executable, str(ROOT / 'tools/browser/run_page.py'), '--timeout', '900',
         '--mount', '/', str(ROOT / 'tools/bench/page'),
         '--mount', '/module.js', str(ROOT / 'hal/wasm/page/module.js'),
         *(word for at, module in modules.items() for word in ('--mount', at, str(module))),
         'bench.html?' + urlencode(asked)],
        capture_output=True, text=True)
    if page.returncode:
        print(page.stdout + page.stderr, end='')
        return NO_BROWSER if page.returncode == NO_BROWSER else 1, ''
    return 0, page.stdout


def compare(args, asked):
    """--ab."""
    modules = [module_of(word, args.build) for word in args.ab]
    if None in modules:
        return 1
    if modules[0] == modules[1]:
        sys.exit('browser_bench: --ab names %s twice' % modules[0])
    status, text = in_browser(dict(zip(('/old.wasm', '/new.wasm'), modules)), {**asked, 'ab': ''})
    if status:
        return status
    old, new = runs(text)
    both = [name for name in old if name in new]
    if not both:
        print('the two modules have no benchmark in common')
        return 1
    print('\n'.join(ab_table({name: old[name] for name in both}, new)))
    for names, only in ('OLD', set(old) - set(new)), ('NEW', set(new) - set(old)):
        if only:
            print('[note] only in %s, not compared: %s' % (names, '; '.join(sorted(only))))
    if modules[0].read_bytes() == modules[1].read_bytes():
        print('[note] the two modules are the same to the byte: what differs above is the noise')
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('name', metavar='NAME', nargs='?')
    ap.add_argument('--ab', nargs=2, metavar=('OLD', 'NEW'))
    ap.add_argument('--filter', default='', metavar='TEXT')
    ap.add_argument('--repeat', type=int, default=5, metavar='N')
    ap.add_argument('--quick', action='store_true')
    ap.add_argument('--no-build', dest='build', action='store_false')
    args = ap.parse_args(argv)
    if bool(args.name) == bool(args.ab):
        ap.error('give a NAME or --ab OLD NEW')
    if args.repeat < 1:
        ap.error('--repeat takes 1 or more')
    asked = {'repeat': args.repeat, 'filter': args.filter, **({'quick': ''} if args.quick else {})}
    if args.ab:
        return compare(args, asked)
    both = {'linux-clang': args.name, 'wasm': args.name + '_browser'}
    if args.build and not all(build(*each) for each in both.items()):
        return 1
    program, module = find('linux-clang', args.name), find('wasm', args.name + '_browser.wasm')
    native = subprocess.run([str(program), '--repeat', str(args.repeat), '--filter', args.filter,
                             *(['--quick'] if args.quick else [])], capture_output=True, text=True)
    print('\n'.join(line for line in native.stdout.splitlines() if line.startswith('#')))
    if native.returncode:
        print(native.stderr, end='')
        return 1
    status, text = in_browser({'/bench.wasm': module}, asked)
    if status:
        return status
    one, other = times(native.stdout), times(text)
    wrong = only_in_one(one, other)
    print(wrong or '\n'.join(table(one, other)))
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main())
