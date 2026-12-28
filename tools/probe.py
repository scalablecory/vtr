#!/usr/bin/env python3
"""A scratch C++ source against the project's headers and libraries: run it, or ask what it costs,
whether it compiles somewhere, and whether its machine code is the same as before.

    tools/probe.py FILE [WHAT] [WHERE] [HEADERS] [--link A,B] [-- ARGS...]

    WHAT     nothing                 compile, link and run FILE; a header is compiled alone
             --no-run                compile and link it
             --sizeof TYPE           the size and alignment of a type, a private one too (repeat it)
             --functions [REGEX]     the bytes and instructions of each function
             --insn                  instructions per operation of its BENCHMARKs (insn.py's ARGS)
    WHERE    --cxx gcc,clang         the compilers, at -O2 (gcc)
             -p PRESET[,PRESET]      as each preset compiles, a cross preset too (linux-gcc is -Og)
             --like TARGET           as this program of the preset is compiled and linked
             --flags="-O3 -mavx2"    more options; repeated, each is a variant of its own
    HEADERS  --at REV | DIR          those of a revision, or of a folder before the tree's
             --against OTHER         compare with another source, a revision or a folder; without a
                                     WHAT, whether the machine code is the same (exit 1 when not)

FILE may be anywhere, the session scratchpad included. The include directories of every library, of
hal/ for the system it is compiled for, and of tools/testing and tools/bench are there, and the
project's language and floating-point settings (C++23, -ffp-contract=off). The program is in
build/probe/; when anything fails, none is left there. Everything after `--` goes to it word for
word.

Libraries: a program that needs none is linked as it is, and no preset is configured for it.
Otherwise those of the headers that it reads, with all that they need, are brought up to date
and linked, from the preset, or linux-gcc or linux-clang for --cxx. A source with TEST_CASEs and no
main() gets the test runner's. --link adds what no header names, such as an implementation; when a
name stays undefined, the message says which library has it. The source is compiled with the
definitions that the libraries it links were (-DVTR_ASYNC_FRAMES=1, for one), or a class would have
two layouts in one program; the line says which, and a --flags with another value is refused.
--sizeof and --functions link nothing, so --cxx has none of them there: ask with -p for the size of
a coroutine's frame, or of what is in one, as the tree has it.

--like TARGET puts FILE in place of the program's first source, and keeps its options, other sources
and libraries: for a program of an image or with sources of its own. What this machine does not run
is linked and not run; without --like, a source for an image is compiled only.

--at REV runs, or asks of, the same FILE with the headers and libraries that REV had. --at DIR takes
a header that the tree does not have, or a changed copy of one, which lies in DIR as #include names
it (DIR/vtr/raster/line.hpp); it is refused when a library that would be linked was compiled with
the tree's. --against prints OTHER's value first, then FILE's: `48 -> 56 bytes`. OTHER is a file
when there is one of that name, then a folder, then a revision.

    tools/probe.py try.cpp --cxx gcc,clang --flags=-O1 --flags=-O2        four programs, each run
    tools/probe.py libraries/x/include/vtr/x/y.hpp --sizeof 'vtr::x::y' -p linux-clang,qemu-cortex-m
    tools/probe.py try.cpp --against main              is its code the same with main's headers?
    tools/probe.py try.cpp --insn --against main -- --by-function 5

Exit: 0; 1 when it does not compile or link, or when --against finds a difference in the code; that
of the program that ran; 2 when it could not be asked. Many headers alone: tools/sweep.py --alone.
The coroutine frames: tools/frames/frames.py. How it works: tools/probe_build.py.
"""
import argparse
import hashlib
import itertools
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import linked  # noqa: E402  the commands of an existing program
import probe_build as building  # noqa: E402
from mutate import held  # noqa: E402
import once  # noqa: E402  an option given twice

OBJDUMP = '/usr/bin/llvm-objdump-20'  # it reads every preset's objects
SHOWN = 20  # functions, and of one's name so many characters
NAME = 110
# A type's place, size and alignment, in the name of a function that sizes_of has compiled.
SIZES = re.compile(r'vtr_probe_is<(\d+)\w*, (\d+)\w*, (\d+)\w*>')
RELOCATION = re.compile(r'\b(?:R_|IMAGE_REL_)[A-Z0-9_]+')
INSTRUCTION = re.compile(r'\s*[0-9a-f]+: ((?:[0-9a-f]{2,8} )+)\s*(.*)')
BENCH = '''#include <vtr/bench/bench.hpp>
    BENCHMARK("mine", n) { for (std::uint64_t i = 0; i < n; ++i) vtr::bench::do_not_optimize(f()); }
    VTR_BENCH_MAIN'''


def parse_args(argv):
    """The options; everything after the first `--` is the program's, word for word
    (argparse alone refused `FILE --no-run -- -x`: an option before `--` made it take
    `--` as an unknown argument)."""
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('file')
    ap.add_argument('args', nargs='*', help='the program\'s arguments (or after --)')
    what = ap.add_mutually_exclusive_group()
    what.add_argument('--no-run', action='store_true')
    what.add_argument('--sizeof', action='append', metavar='TYPE')
    what.add_argument('--functions', nargs='?', const='', metavar='REGEX')
    what.add_argument('--insn', action='store_true')
    ap.add_argument('--cxx', metavar='gcc,clang')
    ap.add_argument('-p', '--preset', metavar='PRESET[,PRESET]')
    ap.add_argument('--like', metavar='TARGET')
    ap.add_argument('--flags', action='append', default=[], metavar='="OPTIONS"')
    ap.add_argument('--at', metavar='REV|DIR')
    ap.add_argument('--against', '--same-code', metavar='FILE|REV|DIR')
    ap.add_argument('--link', default='', metavar='COMPONENT[,COMPONENT]')
    rest = []
    if '--' in argv:
        k = argv.index('--')
        argv, rest = argv[:k], argv[k + 1:]
    a = once.refuse_two(ap).parse_args(argv)
    a.args += rest
    if a.cxx is not None and (a.preset or a.like):
        ap.error('--cxx: a preset says which compiler: -p linux-gcc,linux-clang')
    a.cxx = [c for c in (a.cxx or 'gcc').split(',') if c]
    if set(a.cxx) - set(building.COMPILERS):
        ap.error('--cxx: gcc, clang or both, gcc,clang')
    if a.against and a.no_run:
        ap.error('--against runs nothing: leave --no-run out')
    asks = a.sizeof or a.functions is not None or a.against and not a.insn
    if a.args and (asks or a.no_run):
        ap.error('nothing is run, so there is no use for %s' % ' '.join(a.args))
    if a.link and asks:
        ap.error('nothing is linked, so there is no use for --link')
    a.link = [n for n in a.link.split(',') if n]
    a.preset = a.preset or ('linux-gcc' if a.like else None)
    return a


class Side:
    """What is compiled: a source with some headers."""

    def __init__(self, source, headers):
        if not os.path.isfile(source):
            raise building.Stop('no such file: %s' % source)
        self.source, self.headers = os.path.abspath(source), headers


def sides_of(a):
    """[FILE's side, that of --against]"""
    headers = building.Headers(a.at)
    out = [Side(a.file, headers)]
    if a.against and os.path.isfile(a.against):
        out.append(Side(a.against, headers))
    elif a.against:
        out.append(Side(a.file, building.Headers(a.against)))
    return out


def failed(name, why):
    """Says that a compile or a link failed."""
    lines = str(why).splitlines()
    errors = [l for l in lines if 'error' in l or 'undefined ' in l][:15]
    print('[FAIL] %s\n    %s' % (name, '\n    '.join(
        l.replace(ROOT + '/', '') for l in errors or lines[-15:])))


def functions(text):
    """({function: its instructions and relocations}, {data section: its bytes}, {function: how
    many bytes it has}) of what objdump -d -r -s says of an object whose functions have sections of
    their own."""
    code, data, size, into, name = {}, {}, {}, None, None
    for line in text.splitlines():
        section = re.match(r'(?:Contents|Disassembly) of section (\S+?):?$', line)
        begins = re.match(r'(?:[0-9a-f]+ )?<(.+)>:$', line)
        instruction = INSTRUCTION.match(re.sub(r'\s', ' ', line))
        if section:
            kept = line.startswith('Contents') and re.match(
                r'\.(?:l?rodata|rdata|l?data|init_array|CRT)', section.group(1))
            into, name = data.setdefault(section.group(1), []) if kept else None, None
        elif begins:
            name = begins.group(1)
            into = code.setdefault(name, [])
            size.setdefault(name, 0)
        elif name and instruction:  # without its address and bytes, which hold no more
            size[name] += len(instruction.group(1).replace(' ', '')) // 2
            into.append(re.sub(r'\s+', ' ', instruction.group(2)))
        elif into is not None and line.strip():
            into.append(re.sub(r'\s+', ' ', line.strip()))

    def counted(m):
        """What the compiler counts through the whole source goes without its number: a table by
        what it holds, and the place of a panic by nothing, as its line is among the data."""
        table = data.get('.rodata.' + m.group(0))
        return m.group(1) + (hashlib.sha256(repr(table).encode()).hexdigest()[:8] if table else '')
    label = re.compile(r'(CSWTCH\.|Lsrc_loc|L\.constant\.)\d+')
    code = {f: [label.sub(counted, l) for l in lines] for f, lines in code.items()}
    by_name = {}
    for section, rows in data.items():
        by_name.setdefault(label.sub(counted, section), []).append(rows)
    return code, by_name, size


def code_of(way, side, obj):
    """functions() of a source. Paths that the code holds (__FILE__) are the same whatever the
    folder of a header and the name of the source."""
    folders = {w[2:] for w in side.headers.words(way.command) if w.startswith('-I')}
    way.compile(side.source, obj, side.headers, '-g0', '-ffunction-sections',
                '-fmacro-prefix-map=%s=probe.cpp' % side.source,
                *['-fmacro-prefix-map=%s/=' % d for d in sorted(folders, key=len)])
    out = subprocess.run([OBJDUMP, '-d', '-r', '-s', obj], capture_output=True, text=True,
                         check=True).stdout
    # Clang names what runs at the start after the file.
    return functions(re.sub(r'_GLOBAL__sub_I_[\w.]+', '_GLOBAL__sub_I_', out))


def brief(name):
    """A function's name on one line: a long one without its template arguments, and cut."""
    before = None
    while len(name) > NAME and name != before:
        before, name = name, re.sub(r'(?<!operator)<[^<>]+>', '\0', name)  # the innermost lists
    name = name.replace('\0', '<>')
    return name if len(name) <= NAME else name[:NAME - 3] + '...'


def instructions(lines):
    return sum(not RELOCATION.search(l) for l in lines)


def one_source(a, name, found):
    """Prints the functions of --functions; its exit status."""
    code, _, size = found
    if not code:
        return no_function(a, name)
    shown = dict(zip(code, building.demangled(list(code))))
    rows = sorted((f for f in code if re.search(a.functions, shown[f])),
                  key=lambda f: (-size[f], shown[f]))
    print('%s: %d of %d function(s), %d bytes' % (name, len(rows), len(code),
                                                  sum(size[f] for f in rows)))
    for f in rows[:SHOWN]:
        print('    %6d bytes %5d instructions  %s' % (
            size[f], instructions(code[f]), brief(shown[f])))
    if len(rows) > SHOWN:
        print('    ... and %d smaller: --functions REGEX chooses' % (len(rows) - SHOWN))
    return 0 if rows else 2


def no_function(a, name):
    print('[INCOMPLETE] %s: %s has no function that is compiled: give the code a caller' % (
        name, a.file))
    return 2


def two_sources(a, name, new, old):
    """Prints which functions differ; 0 when none does, nor the constants."""
    (one, data, size), (two, other, before) = new, old
    every = sorted({*one, *two})
    if not every:
        return no_function(a, name)
    shown = dict(zip(every, building.demangled(every)))
    asked = [f for f in every if re.search(a.functions or '', shown[f])]
    if not asked:
        print('[INCOMPLETE] %s: no function matches %s' % (name, a.functions))
        return 2
    differ = [f for f in asked if one.get(f) != two.get(f)]
    others = data != other
    print('[%s] %s: %d function(s)%s%s' % (
        'DIFFERS' if differ or others else 'ok', name, len(asked),
        ', %d differ' % len(differ) if differ else ', the same code',
        ', other constants or data' if others else ''))
    for f in sorted(differ, key=lambda f: -abs(size.get(f, 0) - before.get(f, 0)))[:SHOWN]:
        print('    %s -> %s  %s' % (*(
            '%d bytes, %d instructions' % (n[f], instructions(x[f])) if f in x else 'none'
            for x, n in ((two, before), (one, size))), brief(shown[f])))
    if len(differ) > SHOWN:
        print('    ... and %d more: --functions REGEX chooses' % (len(differ) - SHOWN))
    if others and not differ:  # a panic holds the number of its line, which any edit moves
        rows = [(s, *pair) for s in sorted({*data, *other}) for pair in itertools.zip_longest(
            *(sum(x.get(s, []), []) for x in (other, data)), fillvalue='none')]
        for section, was, now in [r for r in rows if r[1] != r[2]][:3]:
            print('    %s: %s -> %s' % (section, was, now))
    return int(bool(differ or others))


def sizes_of(way, side, types, out_dir):
    """[(size, alignment)] of TYPES, from the names of functions made for them."""
    source, obj = (os.path.join(out_dir, 'sizeof' + end) for end in ('.cpp', '.o'))
    with open(source, 'w', encoding='utf-8') as f:
        f.write('#include %s\ntemplate <decltype(sizeof(0))...> void vtr_probe_is() {}\n'
                % building.include_of(side.source, way.preset))
        for i, t in enumerate(types):
            f.write('using vtr_probe_%d = %s;\ntemplate void vtr_probe_is<%d, sizeof(vtr_probe_%d)'
                    ', alignof(vtr_probe_%d)>();\n' % (i, t, i, i, i))
    way.compile(source, obj, side.headers, '-fno-access-control')
    named = subprocess.run([building.NM, '-C', obj], capture_output=True, text=True,
                           check=True).stdout
    found = {int(i): (int(size), int(align)) for i, size, align in SIZES.findall(named)}
    return [found[i] for i in range(len(types))]


def sizes(a, way, sides, out_dir):
    found = [sizes_of(way, side, a.sizeof, out_dir) for side in sides]
    for i, t in enumerate(a.sizeof):
        size, align = found[0][i]
        old, before = found[-1][i]
        print('%s: %s: %s%d bytes, aligned to %s%d' % (
            way.name, t, '%d -> ' % old if len(sides) > 1 else '', size,
            '%d -> ' % before if before != align else '', align))
    return 0


def header_alone(way, side, out_dir):
    source = os.path.join(out_dir, 'alone.cpp')
    with open(source, 'w', encoding='utf-8') as f:
        f.write('#include %s\n' % building.include_of(side.source, way.preset))
    way.compile(source, os.path.join(out_dir, 'alone.o'), side.headers)
    print('[ok] %s compiles alone (%s)' % (os.path.relpath(side.source, ROOT), way.name))
    return 0


def programs(a, way, sides, exe):
    """Makes the program, runs it or counts its instructions; its exit status."""
    if not way.program and not building.links(way.preset):
        way.compile(sides[0].source, exe + '.o', sides[0].headers)
        print('[ok] compiled %s (%s); a program of %s needs its board: --like TARGET links it as '
              'TARGET is' % (a.file, way.name, way.preset))
        return 0
    made = []
    for side, path in zip(sides, (exe, exe + '-base')):
        libs, added = building.program(way, side.source, path, side.headers, a.link)
        made.append(path)
        print('[ok] compiled %s (%s)%s%s%s%s -> %s' % (
            os.path.relpath(side.source), way.name,
            ' with the headers of %s' % side.headers.name if side.headers.name else '',
            ', in place of %s of %s' % (os.path.basename(way.program.sources[0]['file']),
                                        a.like) if way.program else '',
            ', linked with ' + ', '.join(libs) if libs else '',
            ', and with %s as they are' % ' '.join(added) if added else '',
            os.path.relpath(path, ROOT)), flush=True)
    if a.no_run:
        return 0
    if not building.runs_here(way.preset):
        print('[note] not run: this machine does not run a program of %s by itself' % way.preset)
        return 0
    if a.insn:
        if way.preset == building.WINDOWS:
            raise building.Stop('--insn counts Linux programs')
        return subprocess.run([
            sys.executable, os.path.join(ROOT, 'tools', 'perf', 'insn.py'), exe, *a.args,
            *(['--base', made[1]] if len(made) > 1 else [])], check=False).returncode
    return subprocess.run([exe, *a.args], check=False).returncode


def ask(a, way, sides, exe, out_dir):
    """Answers for one way; its exit status."""
    if a.sizeof:
        return sizes(a, way, sides, out_dir)
    if a.insn or not a.against and a.functions is None:
        if a.file.endswith(('.hpp', '.h', '.inc')):
            if a.insn:
                raise building.Stop('--insn takes a source with a BENCHMARK')
            return header_alone(way, sides[0], out_dir)
        return programs(a, way, sides, exe)
    found = [code_of(way, side, exe + '-%d.o' % i) for i, side in enumerate(sides)]
    return two_sources(a, way.name, *found) if a.against else one_source(a, way.name, found[0])


def main(argv=None):
    a = parse_args(sys.argv[1:] if argv is None else argv)
    why = held.refusal(ROOT)  # it would read a mutant
    if why:
        print(why)
        return 2
    out_dir = os.path.join(ROOT, 'build', 'probe')
    os.makedirs(out_dir, exist_ok=True)
    stem, worst = os.path.join(out_dir, os.path.splitext(os.path.basename(a.file))[0]), 0
    try:
        sides = sides_of(a)
        if a.insn:
            with open(a.file, encoding='utf-8') as f:
                if 'BENCHMARK' not in f.read():
                    raise building.Stop('--insn counts what a BENCHMARK repeats:\n    ' + BENCH)
        import check
        ways = building.ways(a.preset and check.presets_named(a.preset), a.cxx, a.like, a.flags,
                             a.file)
        for i, way in enumerate(ways):
            exe = stem + ('-%d' % i if len(ways) > 1 else '') + (
                '.exe' if way.preset == building.WINDOWS else '')
            try:
                status = ask(a, way, sides, exe, out_dir)
            except building.Failed as why:
                failed('%s %s' % (a.file, why.what), why)
                status = 2 if a.against and not a.insn else 1
            worst = worst or status
    except linked.Unknown as why:
        print('[FAIL] --like: %s' % why)
        return 1
    except building.Stop as why:
        print('[FAIL] %s' % why)
        return 2
    return worst


if __name__ == '__main__':
    sys.exit(main())
