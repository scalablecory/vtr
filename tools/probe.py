#!/usr/bin/env python3
"""Compile and run a scratch C++ probe against the project's headers and libraries.

    tools/probe.py FILE.cpp [--link tcp,netstack] [--cxx clang] [--flags=-march=x86-64-v3]
                   [--no-run] [-- ARGS...]
    tools/probe.py FILE.cpp -p windows-clang [-- ARGS...]
    tools/probe.py FILE.cpp --like TARGET [-p PRESET] [-- ARGS...]
    tools/probe.py FILE.cpp --same-code OTHER.cpp [-p PRESET[,PRESET]]
    tools/probe.py HEADER --sizeof TYPE [--sizeof TYPE] [-p PRESET[,PRESET]]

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

`-p windows-clang` compiles as that preset does (configuring it when it is not) and runs the
program on Windows through WSL. `--same-code` tells whether two sources give the same machine
code, function by function (exit 1 when not), and `--sizeof` the size and alignment of types that
FILE declares; neither runs or links anything, so with -p they do so for any preset, one line
each, by the flags it compiles a source with. Without -p they use --cxx.

`--like TARGET` makes the program that TARGET is in that preset (linux-gcc), with FILE in place of
its first source: the same include directories in the same order, options, other sources and
libraries, which it builds first. Without it a header that both systems have, such as
vtr/net/system_network.hpp, is found in Linux's component on windows-clang too. On Windows the
guard against listening beyond this computer is linked as it is in TARGET. A program of an image
or of another processor is linked and not run. With --same-code and --sizeof, TARGET says only how
to compile.

This replaces the hand-built `-I` loops of earlier sessions (review 2026-12-09, L5.13).
"""
import argparse
import glob
import json
import os
import re
import shlex
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import linked  # noqa: E402  the commands of an existing program

COMPILERS = {'gcc': '/usr/bin/g++-14', 'clang': '/usr/bin/clang++-20'}
OBJDUMP = '/usr/bin/llvm-objdump-20'  # it reads every preset's objects
WINDOWS = 'windows-clang'
# The numbers in the name of a type that is not complete, which both compilers print.
SIZES = re.compile(r'vtr_probe_is<(\d+)\w*, (\d+)\w*, (\d+)\w*>')

RELOCATION = re.compile(r'\b(?:R_|IMAGE_REL_)[A-Z0-9_]+')


def include_dirs():
    dirs = sorted(glob.glob(os.path.join(ROOT, 'libraries', '*', '*', 'include')))
    dirs += sorted(glob.glob(os.path.join(ROOT, 'hal', '*', 'include')))
    dirs += sorted(glob.glob(os.path.join(ROOT, 'hal', '*', '*', 'include')))
    dirs.append(os.path.join(ROOT, 'tools', 'testing', 'include'))
    return [d for d in dirs if os.path.isdir(d)]


def libraries(names, preset):
    out = []
    for n in names:
        found = glob.glob(os.path.join(ROOT, 'build', preset, 'vtr', n, 'libvtr_*.a')) + \
            glob.glob(os.path.join(ROOT, 'build', preset, 'vtr', n, 'vtr_*.lib'))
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
    ap.add_argument('--cxx', choices=sorted(COMPILERS))
    ap.add_argument('--flags', default='', help='extra compiler flags')
    ap.add_argument('-p', '--preset', help='where --link finds libraries (linux-gcc); or '
                    'windows-clang; or what --same-code and --sizeof compile for')
    ap.add_argument('--like', metavar='TARGET', help='compile and link as this program is')
    ap.add_argument('--no-run', action='store_true')
    ap.add_argument('--same-code', metavar='OTHER')
    ap.add_argument('--sizeof', action='append', metavar='TYPE')
    rest = []
    if '--' in argv:
        k = argv.index('--')
        argv, rest = argv[:k], argv[k + 1:]
    a = ap.parse_args(argv)
    a.args += rest
    if a.preset and ',' in a.preset and not (a.same_code or a.sizeof):
        ap.error('-p: one preset, but for --same-code and --sizeof')
    if a.like:
        if a.cxx is not None:
            ap.error('--like: the preset says which compiler, so no --cxx')
        a.preset = a.preset or 'linux-gcc'
    a.cxx = a.cxx or 'gcc'
    return a


def own_command(a):
    return [COMPILERS[a.cxx], '-std=c++23', '-O2', '-g', '-ffp-contract=off', '-Wall',
            *shlex.split(a.flags), *['-I' + d for d in include_dirs()]]


def command_of(units, flags):
    """How a preset compiles a C++ source, from its compile database: a library test's command
    without the source and its outputs, with every include directory."""
    from mutate import compile as compiling
    cxx = [u for u in units if u['file'].endswith('.cpp')]
    unit = min(cxx, key=lambda u: ('/libraries/' not in u['file'], '/tests/' not in u['file'],
                                   u['file']))
    words = compiling.syntax_command(unit)
    out = words.index('-o')
    del words[out:out + 2]
    here = os.path.normpath(os.path.join(unit['directory'], unit['file']))
    return [w for w in words if w != '-c' and
            os.path.normpath(os.path.join(unit['directory'], w)) != here] + \
        shlex.split(flags) + ['-I' + d for d in include_dirs()]


def commands(a):
    """[(name, the command without a source)] of what -p or --cxx ask for; None after saying
    that a preset cannot be configured."""
    if not a.preset:
        return [(a.cxx, own_command(a))]
    import check
    out = []
    for preset in check.presets_named(a.preset):
        if not check.ensure_configured(preset):
            return None
        if a.like:
            program = linked.Program(os.path.join(ROOT, 'build', preset), a.like)
            out.append((preset, [*program.compile(program.sources[0]), *shlex.split(a.flags)]))
            continue
        with open(os.path.join(ROOT, 'build', preset, 'compile_commands.json')) as f:
            out.append((preset, command_of(json.load(f), a.flags)))
    return out


def failed(name, p):
    """Says that a compile failed. A failed link names its missing symbols on "undefined
    reference" lines (GNU ld) or "undefined symbol" (lld); the "error" line alone does not say
    which library."""
    errors = [l for l in p.stderr.splitlines()
              if 'error' in l or 'undefined reference' in l or 'undefined symbol' in l][:15]
    print('[FAIL] compile %s\n    %s' % (name, '\n    '.join(
        (l.replace(ROOT + '/', '') for l in errors or p.stderr.splitlines()[-15:]))))


def functions(text):
    """({function: its instructions and relocations}, {data section: its bytes}) of what
    objdump -d -r -s says of an object whose functions have sections of their own."""
    code, data, into = {}, {}, None
    for line in text.splitlines():
        section = re.match(r'(?:Contents|Disassembly) of section (\S+?):?$', line)
        name = re.match(r'(?:[0-9a-f]+ )?<(.+)>:$', line)
        if section:
            kept = line.startswith('Contents') and re.match(
                r'\.(?:l?rodata|rdata|l?data|init_array|CRT)', section.group(1))
            into = data.setdefault(section.group(1), []) if kept else None
        elif name:
            into = code.setdefault(name.group(1), [])
        elif into is not None and line.strip():
            into.append(re.sub(r'\s+', ' ', line.strip()))
    return code, data


def same_code(a, out_dir):
    """--same-code; 0 when every command gives the same code, 1 when one does not, 2 when a
    source does not compile."""
    worst, them = 0, commands(a)
    if them is None:
        return 2
    for name, command in them:
        got = []
        for i, source in enumerate((a.file, a.same_code)):
            obj = os.path.join(out_dir, 'same-%d.o' % i)
            p = subprocess.run([*command, '-g0', '-ffunction-sections', '-c',
                                os.path.abspath(source), '-o', obj],
                               capture_output=True, text=True)
            if p.returncode:
                failed('%s (%s)' % (source, name), p)
                return 2
            got.append(functions(subprocess.run(
                [OBJDUMP, '-d', '-r', '-s', '--no-show-raw-insn', obj], capture_output=True,
                text=True, check=True).stdout))
        (one, data), (two, other) = got
        differ = sorted(f for f in {*one, *two} if one.get(f) != two.get(f))
        if differ or data != other:
            worst = 1
        print('[%s] %s: %d function(s)%s' % (
            'ok' if one == two and data == other else 'DIFFERS', name, len(one),
            ', the same code' + ('' if data == other else ', other constants or data')
            if not differ else ', %d differ:' % len(differ)))
        for f in differ[:20]:
            print('    %s: %s -> %s instructions' % (f, *(
                sum(not RELOCATION.search(l) for l in x[f]) if f in x else 'no'
                for x in (one, two))))
        if not one:
            print('[INCOMPLETE] %s has no function that is compiled: give the code a caller'
                  % a.file)
            return 2
    return worst


def sizes(a, out_dir):
    """--sizeof; 0, or 1 when a type has no size there."""
    source = os.path.join(out_dir, 'sizeof.cpp')
    with open(source, 'w', encoding='utf-8') as f:
        f.write('#include "%s"\ntemplate <decltype(sizeof(0))...> struct vtr_probe_is;\n'
                % os.path.abspath(a.file))
        for i, t in enumerate(a.sizeof):
            f.write('using vtr_probe_%d = %s;\nvtr_probe_is<%d, sizeof(vtr_probe_%d), '
                    'alignof(vtr_probe_%d)> vtr_probe_value_%d;\n' % (i, t, i, i, i, i))
    status, them = 0, commands(a)
    if them is None:
        return 1
    for name, command in them:
        p = subprocess.run([*command, '-fsyntax-only', source], capture_output=True, text=True)
        found = {int(i): (size, align) for i, size, align in SIZES.findall(p.stderr)}
        for i, t in enumerate(a.sizeof):
            if i in found:
                print('%s: %s: %s bytes, aligned to %s' % (name, t, *found[i]))
        if len(found) < len(a.sizeof):
            failed('%s for %s' % (a.file, name), p)
            status = 1
    return status


def runs_here(preset):
    """Whether this machine runs a program of the preset by itself."""
    return preset == WINDOWS or preset.startswith('linux-') and preset != 'linux-aarch64'


def like(a, src, out_dir):
    """--like: the exit status of the program, or 1 when it was not made."""
    import check
    build = os.path.join(ROOT, 'build', a.preset)
    if not check.build(a.preset, [a.like]):  # its libraries, other sources and generated headers
        return 1
    program = linked.Program(build, a.like)
    stem = os.path.join(out_dir, '%s-like-%s-%s' % (
        os.path.splitext(os.path.basename(src))[0], a.like, a.preset))
    exe = stem + os.path.splitext(program.output)[1]
    # A scratch source may have the warnings that the tree refuses.
    for command, where in (
            ([*program.compile(program.sources[0]), '-Wno-error', *shlex.split(a.flags), '-c', src,
              '-o', stem + '.o'], program.sources[0]['directory']),
            (program.link(exe, {program.objects[0]: stem + '.o'}) +
             libraries([n for n in a.link.split(',') if n], a.preset), build)):
        p = subprocess.run(command, cwd=where, capture_output=True, text=True)
        if p.returncode:
            failed(a.file, p)
            return 1
    print('[ok] compiled %s as %s is on %s, in place of %s -> %s' % (
        a.file, a.like, a.preset, os.path.relpath(os.path.join(
            program.sources[0]['directory'], program.sources[0]['file']), ROOT),
        os.path.relpath(exe, ROOT)), flush=True)
    if a.no_run or not runs_here(a.preset):
        if not a.no_run:
            print('[note] not run: this machine does not run a program of %s by itself' % a.preset)
        return 0
    return subprocess.run([exe] + a.args).returncode


def main(argv=None):
    a = parse_args(sys.argv[1:] if argv is None else argv)
    try:
        return run(a)
    except linked.Unknown as why:
        print('[FAIL] --like: %s' % why)
        return 1


def run(a):
    src = os.path.abspath(a.file)
    out_dir = os.path.join(ROOT, 'build', 'probe')
    os.makedirs(out_dir, exist_ok=True)
    if a.like and not (a.same_code or a.sizeof):
        return like(a, src, out_dir)
    if a.same_code:
        return same_code(a, out_dir)
    if a.sizeof:
        return sizes(a, out_dir)
    windows = a.preset == WINDOWS
    exe = os.path.join(out_dir, os.path.splitext(os.path.basename(src))[0]) + \
        ('.exe' if windows else '')
    them = commands(a) if windows else [(a.cxx, own_command(a))]
    if them is None:
        return 1
    libs = libraries([n for n in a.link.split(',') if n], a.preset or 'linux-gcc')
    # Twice: static libraries in either dependency order.
    p = subprocess.run([*them[0][1], src, *libs, *libs, '-o', exe,
                        *(['-fuse-ld=lld'] if windows else [])], capture_output=True, text=True)
    if p.returncode != 0:
        failed(a.file, p)
        return 1
    print('[ok] compiled %s -> %s' % (a.file, os.path.relpath(exe, ROOT)), flush=True)
    if a.no_run:
        return 0
    return subprocess.run([exe] + a.args).returncode


if __name__ == '__main__':
    sys.exit(main())
