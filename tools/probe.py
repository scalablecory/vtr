#!/usr/bin/env python3
"""Compile and run a scratch C++ probe against the project's headers and libraries.

    tools/probe.py FILE.cpp [--link tcp,netstack] [--cxx clang] [--flags=-march=x86-64-v3]
                   [--no-run] [-- ARGS...]

For experiments that are not tests yet: a numerical sweep, a reproduction, a quick
measurement. It adds every include/ directory under libraries/, hal/ and tools/testing,
compiles with the project's floating-point and language settings (C++23, -O2, -g,
-ffp-contract=off), links the static libraries named by --link from build/<preset>/ (build
them first with `tools/check.py build`), and runs the result unless --no-run. The binary
goes to build/probe/. FILE may be anywhere, the session scratchpad included.

--cxx gcc (default, /usr/bin/g++-14) or clang (/usr/bin/clang++-20); never the plain
`clang` on PATH (llvm-mos on the development machine). --flags adds compiler flags, given
with `=` because they start with `-`: `--flags="-march=x86-64-v3 -ffp-contract=fast"` shows
what contraction changes.

This replaces the hand-built `-I` loops of earlier sessions (review 2026-12-09, L5.13).
"""
import argparse
import glob
import os
import shlex
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
COMPILERS = {'gcc': '/usr/bin/g++-14', 'clang': '/usr/bin/clang++-20'}


def include_dirs():
    dirs = sorted(glob.glob(os.path.join(ROOT, 'libraries', '*', '*', 'include')))
    dirs += sorted(glob.glob(os.path.join(ROOT, 'hal', '*', 'include')))
    dirs += sorted(glob.glob(os.path.join(ROOT, 'hal', '*', '*', 'include')))
    dirs.append(os.path.join(ROOT, 'tools', 'testing', 'include'))
    return [d for d in dirs if os.path.isdir(d)]


def libraries(names, preset):
    out = []
    for n in names:
        found = glob.glob(os.path.join(ROOT, 'build', preset, 'vtr', n, 'libvtr_*.a'))
        if not found:
            sys.exit('probe: no static library for %r under build/%s/vtr/%s/ (build it with '
                     'tools/check.py build -p %s --lib %s)' % (n, preset, n, preset, n))
        out += found
    return out


def parse_args(argv):
    """The options; everything after the first `--` is the program's, word for word
    (argparse alone refused `FILE --no-run -- -x`: an option before `--` made it take
    `--` as an unknown argument)."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('file')
    ap.add_argument('args', nargs='*', help='the program\'s arguments (or after --)')
    ap.add_argument('--link', default='', help='components whose static libraries to link')
    ap.add_argument('--cxx', choices=sorted(COMPILERS), default='gcc')
    ap.add_argument('--flags', default='', help='extra compiler flags')
    ap.add_argument('-p', '--preset', default='linux-gcc', help='where --link finds libraries')
    ap.add_argument('--no-run', action='store_true')
    rest = []
    if '--' in argv:
        k = argv.index('--')
        argv, rest = argv[:k], argv[k + 1:]
    a = ap.parse_args(argv)
    a.args += rest
    return a


def main(argv=None):
    a = parse_args(sys.argv[1:] if argv is None else argv)
    src = os.path.abspath(a.file)
    out_dir = os.path.join(ROOT, 'build', 'probe')
    os.makedirs(out_dir, exist_ok=True)
    exe = os.path.join(out_dir, os.path.splitext(os.path.basename(src))[0])
    libs = libraries([n for n in a.link.split(',') if n], a.preset)
    cmd = [COMPILERS[a.cxx], '-std=c++23', '-O2', '-g', '-ffp-contract=off', '-Wall',
           *shlex.split(a.flags), *['-I' + d for d in include_dirs()], src, *libs,
           *libs, '-o', exe]  # twice: static libraries in either dependency order
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        # A failed link names its missing symbols on "undefined reference" lines (GNU ld)
        # or "undefined symbol" (lld); the "error" line alone does not say which library.
        errors = [l for l in p.stderr.splitlines()
                  if 'error' in l or 'undefined reference' in l
                  or 'undefined symbol' in l][:15]
        print('[FAIL] compile %s\n    %s' % (a.file, '\n    '.join(
            (l.replace(ROOT + '/', '') for l in errors or p.stderr.splitlines()[-15:]))))
        return 1
    print('[ok] compiled %s -> %s' % (a.file, os.path.relpath(exe, ROOT)), flush=True)
    if a.no_run:
        return 0
    return subprocess.run([exe] + a.args).returncode


if __name__ == '__main__':
    sys.exit(main())
