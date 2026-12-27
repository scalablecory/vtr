#!/usr/bin/env python3
"""Limits on the instructions of a component's benchmarks, as frames.json is one on frames.

  counts.py check SPEC BENCH_BINARY
  counts.py write SPEC BENCH_BINARY [NAME...]

SPEC is the counts.json beside the component's benches, what BENCH_BINARY (its `vtr_benchmark`
on linux-clang) counted when it was written:

  {"compiler": "Ubuntu Clang 20.1.2",
   "cases": {"fat: create and remove a file": {"iterations": 200, "instructions": 22531.9}}}

`check` counts each case again (insn.py: callgrind, one operation, start-up taken off). It fails
when one takes over 5 % more, and when one takes over 5 % fewer, whose lower count is then the
one to hold; a case that the program no longer has fails too. The count does not depend on the
load or on the x86-64 processor, and hardly on the build: ten counts of nine cases, each with
another environment, lay within 0.03 % of each other, and those of a second build too. A case
takes 1 to 2 s. The program's benches that SPEC does not list are named, and pass.

`write` puts the counts of SPEC's cases, or of the NAMEd ones, into SPEC, and prints what changed.
A NAME that SPEC lacks is added, with as many iterations as make about 5 million instructions;
they stay in SPEC, since the cost of an operation can depend on how many came before it. A SPEC
that is not there yet is made. Say why a count rose in the message of the commit that raises it.

`vtr_benchmark(... COUNTS benchmarks/counts.json)` makes `check` the test NAME_counts.
Exit status: 0, or 1 when a case is off; 77 (a skip) without valgrind; 2 for a SPEC, a NAME or a
program that cannot be used.
Tests: tools/tests/test_counts.py; mutations: tools/tests/counts_mutations.json."""
import argparse
import json
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import insn  # noqa: E402

MARGIN = 0.05
AIM = 5_000_000  # instructions of a new case's run
MOST = 10_000  # iterations of it


class Unusable(Exception):
    """Why nothing can be compared."""


def program(binary):
    """(the compiler that built `binary`, the names of its benchmarks)."""
    try:
        out = subprocess.run([binary, '--iterations', '0'], capture_output=True, text=True,
                             check=True).stdout
    except (OSError, subprocess.CalledProcessError) as why:
        raise Unusable('%s does not run: %s' % (binary, why)) from why
    compiler = re.search(r'^# compiler: (.*?)(?: \(.*\))?$', out, re.M)
    return (compiler.group(1) if compiler else 'unknown',
            [m.group(1) for m in map(insn.NAME.match, out.splitlines()) if m])


def count(binary, name, iterations):
    """The instructions of one operation, over `iterations` of them."""
    with tempfile.TemporaryDirectory(prefix='counts.') as tmp:
        return round(insn.cost(binary, name, iterations, tmp, 0)[0], 1)


def iterations_for(per_operation):
    return max(2, min(MOST, round(AIM / max(per_operation, 1))))


def read(path):
    try:
        spec = json.loads(Path(path).read_text(encoding='utf-8'))
        for case in spec['cases'].values():
            if case['iterations'] < 1 or case['instructions'] <= 0:
                raise ValueError('a case without iterations or instructions')
        spec['compiler']  # what a failure compares
    except (OSError, ValueError, KeyError, TypeError) as why:
        raise Unusable('%s: %s' % (path, why)) from why
    if not spec['cases']:
        raise Unusable('%s has no case' % path)
    return spec


def check(path, binary):
    spec, (compiler, names) = read(path), program(binary)
    off = []
    for name, case in spec['cases'].items():
        if name not in names:
            print('[GONE] %s: %s has no such benchmark' % (name, binary))
            off.append(name)
            continue
        now, limit = count(binary, name, case['iterations']), case['instructions']
        far = abs(now - limit) > MARGIN * limit
        if far:
            off.append(name)
        print('%s %s: %.1f instructions an operation, %+.1f %% of the %.1f in %s' % (
            '[ok]' if not far else '[MORE]' if now > limit else '[FEWER]',
            name, now, (now / limit - 1) * 100, limit, Path(path).name), flush=True)
    left = [n for n in names if n not in spec['cases']]
    print('counts: %d of %d within %d %%%s' % (
        len(spec['cases']) - len(off), len(spec['cases']), MARGIN * 100,
        '; without a limit: ' + '; '.join(left) if left else ''))
    if not off:
        return 0
    if compiler != spec['compiler']:
        print('counted with %s, and this program is of %s' % (spec['compiler'], compiler))
    there = [n for n in off if n in names]
    if there:
        print('Which functions: tools/perf/insn.py %s --exact %s --iterations %d --by-function 10 '
              '--base-rev' % (shlex.quote(str(binary)), shlex.quote(there[0]),
                              spec['cases'][there[0]]['iterations']))
    print('If it is meant, or fewer: tools/perf/counts.py write %s %s, and the reason in the '
          "commit's message" % (shlex.quote(str(path)), shlex.quote(str(binary))))
    return 1


def write(path, binary, wanted):
    spec = read(path) if Path(path).exists() else {'cases': {}}
    spec['compiler'], names = program(binary)
    for name in wanted:
        if name not in names:
            raise Unusable('%s has no benchmark %r; it has: %s' % (
                binary, name, '; '.join(names)))
    if not wanted and not spec['cases']:
        raise Unusable('name the benchmarks to count; %s has: %s' % (binary, '; '.join(names)))
    for name in wanted or list(spec['cases']):
        old = spec['cases'].get(name)
        if name not in names:
            del spec['cases'][name]
            print('%s: gone' % name)
            continue
        many = old['iterations'] if old else iterations_for(count(binary, name, 10))
        now = count(binary, name, many)
        if not old:
            print('%s: %.1f, new, over %d iterations' % (name, now, many))
        elif now != old['instructions']:
            print('%s: %.1f, was %.1f (%+.1f %%)' % (
                name, now, old['instructions'], (now / old['instructions'] - 1) * 100))
        spec['cases'][name] = {'iterations': many, 'instructions': now}
    rows = ',\n'.join('    %s: %s' % (json.dumps(n), json.dumps(c))
                      for n, c in spec['cases'].items())
    Path(path).write_text('{\n  "compiler": %s,\n  "cases": {\n%s\n  }\n}\n' % (
        json.dumps(spec['compiler']), rows), encoding='utf-8')
    return 0


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('command', choices=('check', 'write'))
    parser.add_argument('spec')
    parser.add_argument('binary')
    parser.add_argument('names', nargs='*', metavar='NAME')
    args = parser.parse_args(argv)
    if args.command == 'check' and args.names:
        parser.error('check counts every case of SPEC')
    if not shutil.which('valgrind'):
        print('counts: valgrind is not on PATH: nothing was counted')
        return 77
    try:
        if args.command == 'check':
            return check(args.spec, args.binary)
        return write(args.spec, args.binary, args.names)
    except Unusable as why:
        print('counts: %s' % why)
        return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
