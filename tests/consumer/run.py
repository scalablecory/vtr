#!/usr/bin/env python3
"""Builds and runs a program that uses vtr from outside the repository, as its reader would.

  run.py WAY --cxx COMPILER [--toolchain FILE]

WAY is a directory here with the program's CMakeLists.txt: `include` (vtr's CMake file and
vtr_require), `first` (the project that the root README shows, whole: its program must print
its settings.out), `subdirectories` (add_subdirectory of two libraries), `package` (each library
installed, then find_package), `own_pages` (programs that bring their own page source, and
one that takes no memory), `traced` (throw-trace's guide's project, which lies with its
examples; its program prints where it threw) or `every_library` (all that a hosted build
has: configured, where
the project's own CMakeLists.txt refuses a target that is no library of vtr's, and every
public header compiled, with the compiler's extensions on and off). `every_library` runs no
program, so it alone takes a toolchain file, Windows'; it is then only configured. The
project is copied to a directory of its own under the system's temporary one, where `vtr` is
a link to this repository. But for `package`, vtr is a guest in that build, and it must
leave the project as it was: its C++ standard and extensions, its tests and what it
installs.
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LIBRARIES = ('coro', 'pools')
OFF = ['-DVTR_BUILD_%s=OFF' % kind for kind in ('TESTS', 'EXAMPLES', 'BENCHMARKS')]
HELLO = {'hello': 'hello from vtr\n'}
PRINTS = {'include': HELLO, 'subdirectories': HELLO, 'package': HELLO,
          'first': {'settings': (HERE / 'first' / 'settings.out').read_text()},
          'own_pages': {'own_file': 'from its own source\n',
                        'own_library': 'from its own source\n', 'takes_none': 'no buffer\n'},
          'traced': {'bakery': ('6.00 euros\n', 'std::invalid_argument: stod\n',
                                ' add_up(...) at bakery.cpp:10\n',
                                ' main at bakery.cpp:17\n')},  # each, among other lines
          'every_library': {}}
# The project of a way that lies elsewhere, and its program's source, copied beside it.
TRACED = ROOT / 'libraries/core/throw-trace/examples'
# What is built of a project, when not all of it.
TARGETS = {'every_library': ('headers_extensions_ON', 'headers_extensions_OFF')}
# vtr's page source is in a program when its name for the reuse list is.
PAGE_SOURCE = 'vtr::alloc::(anonymous namespace)::reuse'
WITHOUT_PAGE_SOURCE = ('own_file', 'own_library', 'takes_none', 'bakery', 'settings')
# A file of the project's own that uses no vtr: both compilers' default is gnu++17.
PLAIN = '''#if __cplusplus >= 202002L || defined(__STRICT_ANSI__)
#error "vtr changed the including project's C++ standard or its extensions"
#endif
'''


class Failed(Exception):
    pass


def run(cmd, cwd):
    p = subprocess.run([str(c) for c in cmd], cwd=cwd, text=True, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
    if p.returncode:
        raise Failed('%s\n%s' % (' '.join(str(c) for c in cmd), first_errors(p.stdout)))
    return p.stdout


def first_errors(out, most=6):
    """The first errors of a compiler, each with the notes that follow it: what comes after them
    is mostly their consequence, thousands of lines of it. All of `out` when it has none."""
    kept, errors = [], 0
    for line in out.splitlines():
        if ' error: ' in line:
            errors += 1
        if errors > most:
            return '\n'.join(kept + ['(and more errors)'])
        if errors and (' error: ' in line or ' note: ' in line):
            kept.append(line)
    return '\n'.join(kept) if errors else out


def configure(source, build, cxx, *options):
    launcher = ['-DCMAKE_CXX_COMPILER_LAUNCHER=ccache'] if shutil.which('ccache') else []
    run(['cmake', '-S', source, '-B', build, '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=' + cxx,
         *launcher, *options], source)


def install(work, cxx):
    """Each library built alone and installed; its dependencies come with it."""
    prefix = work / 'prefix'
    for name in LIBRARIES:
        build = work / ('build-' + name)
        configure(ROOT / 'libraries/core' / name, build, cxx,
                  '-DCMAKE_INSTALL_PREFIX=%s' % prefix, *OFF)
        run(['cmake', '--build', build], work)
        run(['cmake', '--install', build], work)
    return prefix


def left_alone(project, build):
    """What vtr as a guest must not add to the project."""
    tests = run(['ctest', '--test-dir', build, '-N'], project)
    if 'Total Tests: 0' not in tests:
        raise Failed("vtr's tests are in the project:\n" + tests)
    prefix = project / 'installed'
    run(['cmake', '--install', build, '--prefix', prefix], project)
    files = [str(f.relative_to(prefix)) for f in prefix.rglob('*') if f.is_file()]
    if files:
        raise Failed("installing the project installs vtr's files: " + ' '.join(files[:5]))


def check(way, cxx, toolchain, work):
    project = work / 'project'
    shutil.copytree(TRACED / 'bakery' if way == 'traced' else HERE / way, project)
    if way == 'traced':
        shutil.copy(TRACED / 'throw_trace_example.cpp', project / 'bakery.cpp')
    options = ['-DCMAKE_TOOLCHAIN_FILE=%s' % toolchain.resolve()] if toolchain else []
    if 'hello' in PRINTS[way]:
        shutil.copy(HERE / 'hello.cpp', project)
    if way == 'package':
        options = ['-DCMAKE_PREFIX_PATH=%s' % install(work, cxx)]
    else:
        os.symlink(ROOT, project / 'vtr')
        (project / 'plain.cpp').write_text(PLAIN)
        with open(project / 'CMakeLists.txt', 'a') as f:
            f.write('add_library(plain OBJECT plain.cpp)\n')
    build = work / 'build'
    configure(project, build, cxx, *options)
    only = ['--target', *TARGETS[way]] if way in TARGETS else []
    if not toolchain:
        run(['cmake', '--build', build, *only], project)
    for name, wanted in PRINTS[way].items():
        said = run([build / name], project)
        if said != wanted if isinstance(wanted, str) else any(x not in said for x in wanted):
            raise Failed('%s printed %r' % (name, said))
        has = PAGE_SOURCE in run(['nm', '-C', build / name], project)
        if has == (name in WITHOUT_PAGE_SOURCE):
            raise Failed("%s has %s of vtr's page source" % (name, 'a copy' if has else 'none'))
    if way != 'package':
        left_alone(project, build)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('way', choices=sorted(PRINTS))
    parser.add_argument('--cxx', required=True)
    parser.add_argument('--toolchain', type=pathlib.Path, help='for every_library, a file')
    a = parser.parse_args()
    if a.toolchain and PRINTS[a.way]:
        parser.error('--toolchain goes with every_library alone: the others run programs')
    with tempfile.TemporaryDirectory(prefix='vtr-consumer-') as work:
        try:
            check(a.way, a.cxx, a.toolchain, pathlib.Path(work))
        except Failed as e:
            print('consumer: %s: %s' % (a.way, e))
            return 1
    print('consumer: %s: ok' % a.way)
    return 0


if __name__ == '__main__':
    sys.exit(main())
