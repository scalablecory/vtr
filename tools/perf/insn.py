#!/usr/bin/env python3
"""Instructions per operation of a benchmark, under callgrind: a count the load does not change.

  insn.py BENCH_BINARY [--filter TEXT | --exact NAME] [--iterations N] [--by-function K]
          [--base OTHER | --base-rev [REV] | --base-headers DIR] [--limit MINUTES]
  insn.py --image ELF [--by-function K]

Runs the binary (a `vtr_benchmark`, whose harness takes `--iterations N`: one run of exactly N
iterations, no calibration) under `valgrind --tool=callgrind` twice per benchmark: once with N
iterations and once with 0. The difference over N is the instructions of one operation, without
start-up, static initialization or the harness's header. A BENCH_BINARY of this checkout's
build/PRESET is built first, so that it is the tree as it is and not what was built last; nothing is
counted when that fails. A copy of it elsewhere is counted as it is. Prints one line per benchmark
whose name holds TEXT (`--filter`; default every benchmark), or for the one named NAME (`--exact`).
A name that other benchmarks' names hold runs them too, as the binary selects by substring: their
instructions, measured apart, are taken off. Each line comes as soon as its benchmark is counted.
After `--limit MINUTES` (5; 0 for none), from when the programs are built, valgrind is stopped and
the last line names the benchmark that it was in: one that does much work per operation needs
fewer `--iterations`.

`--by-function K` adds the K functions with the largest self cost per operation (the same
difference, function by function; names without their file, so a function inlined in several places
counts once per name), with a line for the rest. `--base OTHER` runs a second binary (the code
before a change), as it is, the same way and prints both counts and the change in percent;
`--base-rev REV` builds that binary from REV's sources (`check.py build --at`), for a BENCH_BINARY
of build/PRESET. Without a REV (then write it after the binary) it is the merge base with main; a
note says when a REV counts main's changes as the branch's. `--base-headers DIR` compares with a
variant that no revision has: this tree's program and the same program with each file
of DIR in place of the header of its name, or of the end of its path (DIR/vtr/raster/line.hpp) when
the tree has several of that name; one that the tree does not have is there for the others to
include. A benchmark that the second binary lacks is printed without a base.

`--image ELF` counts a Cortex-M or RV32 image under QEMU instead, from its reset to its exit,
and prints the K functions (20) that executed most (image_insn.py): all that the image does, its
start and its printing included, so give it one that repeats what you ask about. It needs
QEMU's build directory, where the counting plugin is, and no valgrind.

Needs valgrind with callgrind_annotate on PATH; each run takes the time of N iterations under
callgrind (about 50 times slower than native: the default N of 10,000 suits operations of up to a
few microseconds). Build the binary optimized (linux-clang, or `-O2`) with debug information for the
function names. The C library's copies are those of a processor without AVX (PLAIN), so another
x86-64 counts the same.

A limit on such counts, checked by a test of the component: counts.py.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import build_at  # noqa: E402
import linked  # noqa: E402
import merge_base  # noqa: E402
import processors  # noqa: E402
sys.path.insert(0, os.path.join(ROOT, 'tools', 'frames'))
import try_copy  # noqa: E402  a program with changed copies of headers
sys.path.insert(0, os.path.join(ROOT, 'tools', 'perf'))
import image_insn  # noqa: E402

LINE = re.compile(r'^\s*([\d,]+)\s+(?:\([^)]*\)\s+)?(.*)$')
NAME = re.compile(r'^\s*(\S.*?)\s{2,}\d+ iters')
# glibc's memcpy, memset and strlen for any x86-64, whatever this processor has: the count is
# then the same elsewhere, and a `rep movsb` does not count once for each byte that it copies.
PLAIN = ('glibc.cpu.hwcaps=-AVX2,-AVX,-BMI2,-ERMS,-FSRM,-SSE4_1,-SSE4_2,-SSSE3'
         ':glibc.cpu.x86_non_temporal_threshold=0xc0000')


# When the counting ends, on time.monotonic's clock (--limit); None: never (counts.py's tests
# have a limit of ctest's).
UNTIL = None


def left():
    """The seconds until the limit, for a program's run: subprocess.TimeoutExpired then."""
    return None if UNTIL is None else max(0.001, UNTIL - time.monotonic())


def names(binary, filt):
    """The benchmark names the binary runs under `filt` (one zero-iteration run)."""
    cmd = [binary, '--iterations', '0'] + (['--filter', filt] if filt else [])
    out = subprocess.run(cmd, capture_output=True, text=True, check=True, timeout=left()).stdout
    return [m.group(1) for m in map(NAME.match, out.splitlines()) if m]


def callgrind(binary, name, iterations, out_dir):
    """Total instructions of one run, and the callgrind output file holding them."""
    out = os.path.join(out_dir, f'cg.{os.getpid()}.{len(os.listdir(out_dir))}')
    cmd = ['valgrind', '--tool=callgrind', f'--callgrind-out-file={out}', binary,
           '--iterations', str(iterations), '--filter', name]
    run = subprocess.run(cmd, capture_output=True, text=True, timeout=left(),
                         env={**os.environ, 'GLIBC_TUNABLES': PLAIN})
    if run.returncode != 0:
        sys.exit(f'insn: {" ".join(cmd)} failed:\n{run.stderr[-2000:]}')
    m = re.search(r'Collected : (\d+)', run.stderr)
    if not m:
        sys.exit(f'insn: no instruction count in callgrind\'s output for {binary}')
    return int(m.group(1)), out


def by_function(path):
    """Self instructions by function name (file prefix and object suffix dropped)."""
    out = subprocess.run(['callgrind_annotate', '--auto=no', '--show-percs=no',
                          '--threshold=100', path], capture_output=True, text=True,
                         check=True, timeout=left()).stdout
    costs = {}
    for line in out.splitlines():
        m = LINE.match(line)
        if not m or 'PROGRAM TOTALS' in line or 'file:function' in line:
            continue
        name = re.sub(r'\s*\[[^\]]*\]$', '', m.group(2))
        head = name.split('(', 1)[0]
        if ':' in head and not head.split(':', 1)[0].endswith(':'):
            prefix = name.split(':', 1)[0]
            if '/' in prefix or prefix.startswith('.') or prefix == '???':
                name = name.split(':', 1)[1]
        costs[name] = costs.get(name, 0) + int(m.group(1).replace(',', ''))
    return costs


def cost(binary, name, iterations, out_dir, top):
    """(instructions per operation, {function: per operation}, {} without `top`) of the
    benchmark `name` alone, or None when the binary has none of that name."""
    ran = names(binary, name)  # every benchmark whose name holds this one's
    if ran.count(name) != 1:
        if ran.count(name):
            sys.exit(f'insn: {binary} has {ran.count(name)} benchmarks named {name!r}')
        return None
    base, base_file = callgrind(binary, name, 0, out_dir)
    full, full_file = callgrind(binary, name, iterations, out_dir)
    per_op, by = (full - base) / iterations, {}
    if top:
        b, f = by_function(base_file), by_function(full_file)
        by = {k: (f.get(k, 0) - b.get(k, 0)) / iterations for k in set(b) | set(f)}
    for other in ran:
        if other != name:
            more, theirs = cost(binary, other, iterations, out_dir, top)
            per_op -= more
            by = {k: by.get(k, 0) - theirs.get(k, 0) for k in set(by) | set(theirs)}
    return per_op, by


def measure(binary, name, iterations, out_dir, top):
    """(instructions per operation, [(per operation, function)] largest first), or None when
    the binary has no benchmark `name`."""
    got = cost(binary, name, iterations, out_dir, top)
    if got is None:
        return None
    rows = sorted(((n, k) for k, n in got[1].items() if abs(n) >= 0.05), reverse=True)
    return got[0], rows


def build(preset, target, root):
    """Builds the tree's own program TARGET, or exits: an old one would be counted in silence."""
    if subprocess.run([sys.executable, os.path.join(root, 'tools', 'check.py'), 'build', '-p',
                       preset, target], stdout=sys.stderr).returncode:
        sys.exit(f'insn: {target} of {preset} is not built, so nothing is counted')


def with_headers(folder, preset, target, out, root):
    """The path of the program TARGET, which is built, with the files of FOLDER in place of the
    tree's headers, linked in OUT."""
    files = sorted(os.path.relpath(os.path.join(at, name), folder)
                   for at, _, names in os.walk(folder) for name in names)
    if not files:
        sys.exit(f'insn: no file in {folder}')
    copies = []
    for f in files:
        try:
            copies.append(try_copy.header_of(f'{os.path.join(folder, f)}={f}', root))
        except try_copy.Bad as e:
            sys.exit(f'insn: {str(e).partition(": say")[0]}: a file of {folder} lies there as the '
                     'end of its header\'s path says, vtr/raster/line.hpp')
    try:
        program = linked.Program(os.path.join(root, 'build', preset), target)
        exe, count = try_copy.make(program, copies, os.path.join(out, 'program'),
                                   processors.build_jobs())
    except (try_copy.Bad, linked.Unknown) as e:
        sys.exit(f'insn: {e}')
    print(f'insn: the base has {", ".join(name for _, name, _ in copies)} of {folder}, '
          f'{count} source(s) compiled again', file=sys.stderr)
    return exe


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter,
                                epilog=__doc__.split('\n\n', 1)[1])
    p.add_argument('binary', nargs='?')
    p.add_argument('--image', metavar='ELF', help='an image under QEMU, by function')
    which = p.add_mutually_exclusive_group()
    which.add_argument('--filter', default='', metavar='TEXT',
                       help='benchmarks whose name holds TEXT')
    which.add_argument('--exact', metavar='NAME', help='the one benchmark named NAME')
    p.add_argument('--iterations', type=int, default=10000, help='operations per run')
    p.add_argument('--by-function', type=int, default=0, metavar='K',
                   help='the K functions costing most per operation')
    base = p.add_mutually_exclusive_group()
    base.add_argument('--base', help='a second binary to compare with (before a change)')
    base.add_argument('--base-rev', metavar='REV', nargs='?', const='',
                      help="compare with the same binary built from REV's sources (default: "
                           'the merge base with main)')
    base.add_argument('--base-headers', metavar='DIR',
                      help="compare with the same binary built with DIR's files in place of the "
                           'headers of their names')
    p.add_argument('--limit', type=float, default=5, metavar='MINUTES',
                   help='the counting ends after these (default 5; 0: no limit)')
    a = p.parse_args(argv)
    if a.limit < 0:
        p.error('--limit takes minutes, or 0 for no limit')
    if bool(a.binary) == bool(a.image):
        p.error('give a BENCH_BINARY or --image ELF')
    if a.image:
        if a.filter or a.exact or a.base or a.base_headers or a.base_rev is not None:
            p.error('--image counts a whole run: only --by-function goes with it')
        try:
            image_insn.show(a.image, a.by_function or 20)
        except image_insn.Failed as e:
            sys.exit(f'insn: {e}')
        return 0
    if a.iterations < 1:
        p.error('--iterations takes 1 or more')
    at = os.path.relpath(os.path.realpath(a.binary), os.path.realpath(ROOT)).split(os.sep)
    if (a.base_headers or a.base_rev is not None) and (at[0] != 'build' or len(at) < 3):
        p.error('%s takes a BENCH_BINARY under %s/build/PRESET' % (
            '--base-headers' if a.base_headers else '--base-rev', ROOT))
    for tool in ('valgrind', 'callgrind_annotate'):
        if not shutil.which(tool):
            sys.exit(f'insn: {tool} is not on PATH')
    with tempfile.TemporaryDirectory(prefix='insn.') as tmp, \
            tempfile.TemporaryDirectory(prefix='insn-base.') as old:
        return count(a, at, tmp, old)


def count(a, at, tmp, old):
    """Counts and prints what the options A name, with files of its own in TMP and those of the
    base in OLD. AT is the binary's path from ROOT, in parts."""
    if at[0] == 'build' and len(at) > 2 and \
            os.path.isfile(os.path.join(ROOT, 'build', at[1], 'CMakeCache.txt')):
        build(at[1], at[-1], ROOT)
    if a.base_headers:
        a.base = with_headers(a.base_headers, at[1], at[-1], old, ROOT)
    selected = names(a.binary, a.exact or a.filter)
    if a.exact is not None:
        if a.exact not in selected:
            sys.exit(f'insn: no benchmark of {a.binary} is named {a.exact!r}' + (
                '; names that hold it: ' + ', '.join(selected) if a.exact and selected else ''))
        selected = [a.exact]
    if not selected:
        sys.exit(f'insn: no benchmark of {a.binary} matches {a.filter!r}')
    if a.base_rev is not None:
        try:
            sha, note = merge_base.base_revision(ROOT, a.base_rev or None)
        except LookupError as e:
            sys.exit(f'insn: {e}')
        print(f'insn: base {sha[:12]}' + (f'; note: {note}' if note else ''), file=sys.stderr)
        a.base = build_at.program(sha, at[1], at[-1], old, ROOT)
    global UNTIL
    UNTIL = time.monotonic() + a.limit * 60 if a.limit else None  # after what was built
    for done, name in enumerate(selected):
        try:
            per_op, rows = measure(a.binary, name, a.iterations, tmp, a.by_function)
            old_cost = a.base and measure(a.base, name, a.iterations, tmp, 0)
        except subprocess.TimeoutExpired:
            sys.exit(f'insn: stopped at the limit of {a.limit:g} min in {name!r}: {done} of '
                     f'{len(selected)} benchmarks counted. Go on with fewer operations '
                     f'(--iterations {max(1, a.iterations // 10)}), one benchmark (--exact NAME) '
                     'or more time (--limit MINUTES)')
        if a.base and not old_cost:
            print(f'{name}: {per_op:.1f} instructions per operation (the base has none)')
        elif a.base:
            before = old_cost[0]
            change = (per_op - before) / before * 100 if before else float('nan')
            print(f'{name}: {per_op:.1f} instructions per operation '
                  f'(base {before:.1f}, {change:+.1f}%)')
        else:
            print(f'{name}: {per_op:.1f} instructions per operation')
        if a.by_function:
            for each, fn in rows[:a.by_function]:
                print(f'  {each:9.1f}  {fn[:120]}')
            rest = sum(r[0] for r in rows[a.by_function:])
            print(f'  {rest:9.1f}  (the rest)')
        sys.stdout.flush()  # into a file too: a long run shows how far it is
    return 0


if __name__ == '__main__':
    sys.exit(main())
