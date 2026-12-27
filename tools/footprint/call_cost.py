#!/usr/bin/env python3
"""What each call of a list costs in bytes, for a decision record's table.

    tools/footprint/call_cost.py FILE [--flags=...]

FILE is C++ up to a line `// calls`: the includes, and the objects that the calls use (declare
them `extern`, so that their values are not known). Each line after it is one statement:

    #include <vtr/web/web.hpp>
    extern vtr::web::request r;
    // calls
    r.text("hello");

For each statement and compiler (GCC 14 and Clang 20, `-Os`), it prints the bytes that the first
such call adds and what each further one does. The first brings the functions and tables that the
call instantiates; both count code, constants, data and unwind tables of the object file, less
those of an empty function. What a library's compiled sources add is not in an object file: a
program's whole growth is `footprint.py diff`'s."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import re
import shlex
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import probe_build  # noqa: E402  the compilers and the include directories

MARK = re.compile(r'^//\s*calls\s*$', re.M)
LOADED = re.compile(r'^(\.(?:text|l?rodata|l?data|bss|tbss|tdata|eh_frame|gcc_except_table|'
                    r'init_array|fini_array)\S*)\s+(\d+)', re.M)


def read(text):
    """(what comes before the calls, [statement])."""
    parts = MARK.split(text)
    if len(parts) != 2:
        raise ValueError('it needs one line `// calls`, and has %d' % (len(parts) - 1))
    calls = [l.strip() for l in parts[1].splitlines()
             if l.strip() and not l.strip().startswith('//')]
    if not calls:
        raise ValueError('no statement after `// calls`')
    return parts[0], calls


def source(before, statement, count):
    """`count` functions, each with the statement once."""
    return before + ''.join('\nvoid vtr_call_cost_%d() { %s }\n' % (i, statement)
                            for i in range(count))


def loaded(text):
    """The bytes of an object that a program loads, from `size -A -d`."""
    return sum(int(size) for _, size in LOADED.findall(text))


def size_of(compiler, flags, text):
    """The bytes of `text` compiled, or RuntimeError with the first errors."""
    # GCC would make one of two equal functions a jump to the other.
    alone = ['-fno-ipa-icf'] if compiler == 'gcc' else []
    with tempfile.TemporaryDirectory() as d:
        obj = os.path.join(d, 'x.o')
        p = subprocess.run([probe_build.COMPILERS[compiler], '-std=c++23', '-Os',
                            '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', *alone,
                            *flags, *['-I' + i for i in probe_build.include_dirs()], '-x', 'c++',
                            '-c', '-', '-o', obj], input=text, capture_output=True, text=True)
        if p.returncode:
            raise RuntimeError('\n'.join([l for l in p.stderr.splitlines() if 'error:' in l][:3]))
        return loaded(subprocess.run(['size', '-A', '-d', obj], capture_output=True, text=True,
                                     check=True).stdout)


def costs(before, statement, size):
    """(what the first call adds, what each further one does); `size(source)`: its bytes."""
    one, two = (size(source(before, statement, n)) - size(source(before, '', n))
                for n in (1, 2))
    return one, two - one


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('file')
    ap.add_argument('--flags', default='', help='extra compiler flags')
    a = ap.parse_args(argv)
    with open(a.file, encoding='utf-8') as f:
        try:
            before, calls = read(f.read())
        except ValueError as e:
            ap.error('%s: %s' % (a.file, e))
    before = '#line 1 "%s"\n' % a.file + before

    def one(job):
        statement, compiler = job
        try:
            return costs(before, statement,
                         lambda text: size_of(compiler, shlex.split(a.flags), text))
        except RuntimeError as e:
            return str(e)
    jobs = [(s, c) for s in calls for c in ('gcc', 'clang')]
    with ThreadPoolExecutor(4) as pool:
        got = dict(zip(jobs, pool.map(one, jobs)))
    print('bytes: the first call, each further one\n%15s %15s  statement' % ('GCC', 'Clang'))
    bad = {}
    for s in calls:
        cells = []
        for c in ('gcc', 'clang'):
            if isinstance(got[s, c], str):
                bad[s, c] = got[s, c]
            cells.append('error' if (s, c) in bad else '%d, %d' % got[s, c])
        print('%15s %15s  %s' % (*cells, s))
    for (s, c), why in bad.items():
        print('[FAIL] %s: %s\n    %s' % (c, s, why.replace(probe_build.ROOT + '/', '')
                                         .replace('\n', '\n    ')))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
