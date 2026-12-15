#!/usr/bin/env python3
"""Build async_trace_probe.cpp in every variant on GCC 14 and Clang 20 and tabulate.

    run.py OUTDIR [--variants 0,1,2,3,4,5] [--skip-callgrind]

For each compiler and variant: the trace of a throw caught three awaits up (machine and
async frames, symbolized with addr2line), the frames an awaited chain allocates, the code
bytes of a coroutine with one child-task await and of one with one leaf await (nm), and
the instructions per await (callgrind's Ir at two loop counts; insensitive to the
machine's load). OUTDIR holds the binaries; nothing is written elsewhere.
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(HERE, 'async_trace_probe.cpp')
COMPILERS = {'gcc': '/usr/bin/g++-14', 'clang': '/usr/bin/clang++-20'}
FLAGS = ['-std=c++23', '-O2', '-g', '-no-pie', '-Wl,--wrap=__cxa_throw']


def build(outdir, compiler, variant):
    exe = os.path.join(outdir, 'probe_%s_%d' % (compiler, variant))
    subprocess.run(['nice', COMPILERS[compiler], *FLAGS, '-DVARIANT=%d' % variant, SOURCE,
                    '-o', exe], check=True)
    return exe


def symbol_table(exe):
    """Function symbols sorted by address: what an image's embedded table would hold."""
    out = subprocess.run(['nm', '-C', '-n', '-S', exe], capture_output=True, text=True,
                         check=True).stdout
    table = []
    for line in out.splitlines():
        parts = line.split(None, 3)
        if len(parts) == 4 and parts[2] in 'tTwW':
            table.append((int(parts[0], 16), int(parts[1], 16), parts[3]))
    return table


def function_at(table, addr):
    for start, size, name in table:
        if start <= addr < start + size:
            return name
    return '??'


def symbolize(exe, text):
    addrs = sorted(set(re.findall(r'0x[0-9a-f]+', text)))
    if not addrs:
        return text
    out = subprocess.run(['addr2line', '-sCe', exe, *addrs], capture_output=True,
                         text=True, check=True).stdout.splitlines()
    table = symbol_table(exe)

    def name(a, is_return_address):
        # A return address is one past its call: name the call's instruction. An async
        # frame's first address is its destroy function's entry: name it as it is.
        fn = function_at(table, int(a, 16) - (1 if is_return_address else 0))
        return '%s (%s)' % (fn, out[addrs.index(a)]) if is_return_address else fn

    lines = []
    for line in text.splitlines():
        if line.startswith(('machine frames', 'async frames')):
            head, _, rest = line.partition(':')
            lines.append(head + ':')
            for tok in rest.split():
                parts = [p for p in tok.split('@') if p != '(nil)']
                if not parts:
                    continue
                if head.startswith('machine'):
                    lines.append('    ' + name(parts[0], True))
                else:
                    shown = [name(parts[0], False)] + [name(p, True) for p in parts[1:]]
                    lines.append('    ' + ' awaited at '.join(shown))
        else:
            lines.append(line)
    return '\n'.join(lines)


def code_bytes(exe, needle):
    out = subprocess.run(['nm', '-C', '--size-sort', '-S', exe], capture_output=True,
                         text=True, check=True).stdout
    return sum(int(line.split()[1], 16) for line in out.splitlines()
               if needle in line and line.split()[2] in 'tTwW')


def instructions(exe, mode, n):
    out = subprocess.run(['valgrind', '--tool=callgrind', '--callgrind-out-file=/dev/null',
                          exe, mode, str(n)], capture_output=True, text=True, check=True)
    m = re.search(r'Collected : (\d+)', out.stderr)
    return int(m.group(1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('outdir')
    ap.add_argument('--variants', default='0,1,2,3,4,5')
    ap.add_argument('--skip-callgrind', action='store_true')
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    rows = []
    for compiler in COMPILERS:
        for v in (int(x) for x in args.variants.split(',')):
            exe = build(args.outdir, compiler, v)
            trace = subprocess.run([exe, 'trace'], capture_output=True, text=True).stdout
            print('==== %s variant %d' % (compiler, v))
            print(symbolize(exe, trace))
            sizes = subprocess.run([exe, 'sizes'], capture_output=True, text=True).stdout
            print(sizes.strip())
            row = [compiler, v, code_bytes(exe, 'child_loop('), code_bytes(exe, 'leaf_loop(')]
            if not args.skip_callgrind:
                for mode in ('child', 'leaf'):
                    lo, hi = instructions(exe, mode, 1000), instructions(exe, mode, 11000)
                    row.append('%.1f' % ((hi - lo) / 10000))
            rows.append(row)
    print('\ncompiler variant child_loop_bytes leaf_loop_bytes Ir/child_await Ir/leaf_await')
    for r in rows:
        print(' '.join(str(x) for x in r))
    return 0


if __name__ == '__main__':
    sys.exit(main())
