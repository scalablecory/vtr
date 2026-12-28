#!/usr/bin/env python3
"""Install each released library as a package and consume it (decision 0003).

For every library whose README says `Status: preview` or `stable` (the released levels),
under libraries/ and hal/: a standalone configure, build and install into one prefix
(dependencies come with it, built from sibling sources), then a consumer project outside
the tree that does `find_package(vtr-<name> <version> REQUIRED)`, links `vtr::<name>` and
compiles a file including every public header the package installed, but for those of
tests/consumer/not_in_one_program.txt. Where the package
brings vtr's page source with it, the program takes a page and gives it back. It must link
and end with status 0. A request for the next minor version must fail (0.x minors are
breaking: SameMinorVersion).

Usage: package_test.py [NAME...]   (default: every released library)
Output: one line per library; logs under build/packages/.
"""
import os
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'build', 'packages')
PREFIX = os.path.join(OUT, 'prefix')
CXX = '/usr/bin/g++-14'
PAGES_CMAKE = '''if(TARGET vtr::system-pages)
  target_compile_definitions(consumer PRIVATE TAKES_A_PAGE)
endif()
'''
MAIN = '''#ifdef TAKES_A_PAGE
#include <vtr/allocators/pages.hpp>
#endif
int main() {
#ifdef TAKES_A_PAGE
  void* page = vtr::alloc::pages::allocate(1);
  if (page == nullptr)
    return 1;
  *static_cast<volatile char*>(page) = 1;
  vtr::alloc::pages::deallocate(page, 1);
#endif
  return 0;
}
'''


def released():
    out = []
    for top in ('libraries', 'hal'):
        for dirpath, _, files in os.walk(os.path.join(ROOT, top)):
            if 'CMakeLists.txt' not in files or 'README.md' not in files:
                continue
            with open(os.path.join(dirpath, 'README.md')) as f:
                head = f.read(400)
            m = re.search(r'^Status: (preview|stable) \(([0-9.]+)\)', head, re.M)
            if m:
                out.append((os.path.basename(dirpath), dirpath, m.group(2)))
    return sorted(out)


def run(cmd, log, cwd=None):
    with open(log, 'a') as f:
        f.write('$ ' + ' '.join(cmd) + '\n')
        f.flush()
        return subprocess.run(cmd, cwd=cwd, stdout=f, stderr=subprocess.STDOUT).returncode == 0


def headers(src):
    """The public ones that one program can have: a header in detail/ is the library's own
    (dependency-rules.md), and tests/consumer/not_in_one_program.txt says which go alone."""
    inc = os.path.join(src, 'include')
    with open(os.path.join(ROOT, 'tests', 'consumer', 'not_in_one_program.txt')) as f:
        alone = {line.split()[0] for line in f if line.startswith('vtr/')}
    out = []
    for dirpath, dirs, files in os.walk(inc):
        dirs[:] = [d for d in dirs if d != 'detail']
        for fn in sorted(files):
            if fn.endswith('.hpp'):
                out.append(os.path.relpath(os.path.join(dirpath, fn), inc))
    return sorted(set(out) - alone)


def check(name, src, version):
    work = os.path.join(OUT, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    log = os.path.join(work, 'log.txt')
    build = os.path.join(work, 'build')
    if not headers(src):
        # The consumer would include nothing and prove only that the package is found.
        return 'no public header under include/'
    if not (run(['cmake', '-S', src, '-B', build, '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=' + CXX,
                 '-DCMAKE_INSTALL_PREFIX=' + PREFIX, '-DVTR_BUILD_TESTS=OFF',
                 '-DVTR_BUILD_EXAMPLES=OFF', '-DVTR_BUILD_BENCHMARKS=OFF'], log) and
            run(['cmake', '--build', build], log) and
            run(['cmake', '--install', build], log)):
        return 'install failed'
    major, minor = version.split('.')[:2]
    for want, should_find in ((version, True), ('%s.%d' % (major, int(minor) + 1), False)):
        consumer = os.path.join(work, 'consumer-' + want)
        os.makedirs(consumer)
        with open(os.path.join(consumer, 'CMakeLists.txt'), 'w') as f:
            f.write('cmake_minimum_required(VERSION 3.28)\nproject(consumer LANGUAGES CXX)\n'
                    'find_package(vtr-%s %s REQUIRED)\nadd_executable(consumer main.cpp)\n'
                    'target_link_libraries(consumer PRIVATE vtr::%s)\n'
                    % (name, want, name))
            f.write(PAGES_CMAKE)
        with open(os.path.join(consumer, 'main.cpp'), 'w') as f:
            for h in headers(src):
                f.write('#include <%s>\n' % h)
            f.write(MAIN)
        cb = os.path.join(consumer, 'build')
        found = run(['cmake', '-S', consumer, '-B', cb, '-G', 'Ninja',
                     '-DCMAKE_CXX_COMPILER=' + CXX, '-DCMAKE_PREFIX_PATH=' + PREFIX], log)
        if found != should_find:
            return ('package %s not found' % want) if should_find else (
                'version %s accepted (should be refused)' % want)
        if found and not run(['cmake', '--build', cb], log):
            return 'consumer does not build against the package'
        if found and not run([os.path.join(cb, 'consumer')], log):
            return 'consumer fails: a memory page could not be taken'
    return None


def main():
    if {'-h', '--help'} & set(sys.argv[1:]):
        print(__doc__, end='')
        return 0
    libs = released()
    if not libs:
        print('packages: no released library (Status: preview or stable) under libraries/ '
              'or hal/')
        return 1
    if len(sys.argv) > 1:
        unknown = sorted(set(sys.argv[1:]) - {l[0] for l in libs})
        if unknown:
            print('packages: not a released library: ' + ', '.join(unknown))
            return 2
        libs = [l for l in libs if l[0] in sys.argv[1:]]
    shutil.rmtree(PREFIX, ignore_errors=True)
    failed = 0
    for name, src, version in libs:
        t = time.time()
        err = check(name, src, version)
        state = 'ok' if err is None else 'FAIL'
        print('[%s] package %s %s (%.1f s)%s' % (state, name, version, time.time() - t,
                                                  '' if err is None else ': ' + err +
                                                  ' (build/packages/%s/log.txt)' % name))
        failed += err is not None
    print('packages: %d of %d failed' % (failed, len(libs)) if failed else
          'packages: all %d installed and consumed' % len(libs))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
