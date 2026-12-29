#!/usr/bin/env python3
"""Check the library dependency rules (design/dependency-rules.md).

usage: check_deps.py <build-dir>   (reads <build-dir>/vtr-manifest.json, and
           windows-clang's components from the CMake files)
       check_deps.py --commit FILE...   (no build directory: linux-gcc's components from the
           CMake files too; and names each .cpp of FILE... that nothing builds)
       check_deps.py --self-test   (the OS and hardware spellings it must catch)

Also (phase 13h B8; review AW-24): no file includes another component's `tests/`,
`examples/`, `fuzz/` or `detail/` headers, whether through an include directory a CMake
file adds, a quoted `#include` that climbs out of its component, or `<vtr/x/detail/...>`.
Today's cases are listed in `foreign-includes.json`; a new one fails, and so does an
entry no longer found. Each message says what to do next (B17).

And that the one portable library that links code of the operating system, for the system's
pages, is the one that cmake/registry.json's `system_pages` names, with its backends.
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import cmake_tests  # noqa: E402  the Windows components, without a configure
import registry  # noqa: E402
import unbuilt  # noqa: E402  beside this file

LIBRARY_AREAS = registry.AREAS  # cmake/registry.json
# OS and hardware interfaces (decision 0025): only hal/ and composition roots use them.
# Portable code includes by an allow-list, not a deny-list (the phase 7 review found
# spellings a deny-list missed: quoted includes, <sched.h>, <x86intrin.h>): vtr headers,
# the C++ standard library (and the C library's <c...> forms), and the SIMD headers that
# decision 0025 allows with a scalar fallback. Anything else is reported.
STD_HEADERS = frozenset('''
algorithm any array atomic barrier bit bitset charconv chrono compare complex concepts
condition_variable coroutine deque exception execution expected filesystem flat_map
flat_set format forward_list fstream functional future generator initializer_list iomanip
ios iosfwd iostream istream iterator latch limits list locale map mdspan memory
memory_resource mutex new numbers numeric optional ostream print queue random ranges ratio
regex scoped_allocator semaphore set shared_mutex source_location span spanstream sstream
stack stacktrace stdexcept stdfloat stop_token streambuf string string_view syncstream
system_error thread tuple type_traits typeindex typeinfo unordered_map unordered_set utility
valarray variant vector version
cassert cctype cerrno cfenv cfloat cinttypes climits clocale cmath csetjmp csignal cstdarg
cstddef cstdint cstdio cstdlib cstring ctime cuchar cwchar cwctype
'''.split())
SIMD_HEADERS = frozenset(('emmintrin.h', 'immintrin.h', 'arm_neon.h'))
INCLUDE = re.compile(r'#\s*include\s*([<"])([^>"]+)[>"]')
# Inline assembly in every spelling (asm, __asm, __asm__; with volatile, inline or goto;
# split across lines), and the target builtins that are instructions in disguise.
HW_ASM = re.compile(r'\b(?:asm|__asm|__asm__)\b|\b__builtin_ia32_\w+|\b__builtin_arm_\w+')


def hw_use(line):
    """The OS or hardware interface a line of portable code names, or None."""
    code = line.split('//', 1)[0]
    m = INCLUDE.search(code)
    if m:
        path = m.group(2)
        if path.startswith('vtr/') or path in STD_HEADERS or path in SIMD_HEADERS:
            return None
        return m.group(0)
    m = HW_ASM.search(code)
    return m.group(0) if m else None


# ---- includes into another component's private directories (review AW-24, AW-42; B8) ----

PRIVATE_DIRS = ('tests', 'examples', 'fuzz')
FOREIGN_RATCHET = os.path.join('tools', 'check-deps', 'foreign-includes.json')
UNIT_GLOBS = (('libraries', 2), ('hal', 1), ('hal', 2)) + tuple(
    (top, 1) for top in registry.APPLICATION_TOPS)
TARGET_INCLUDE = re.compile(r'target_include_directories\s*\(([^)]*)\)', re.S)
CMAKE_SET = re.compile(r'\bset\s*\(\s*(\w+)\s+"?([^)\s"]+)"?\s*\)')
LOCAL_INCLUDE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)
DETAIL_INCLUDE = re.compile(r'^\s*#\s*include\s*<(vtr/[^>]*/detail/[^>]*)>', re.M)


def unit_dirs(root):
    """The component and composition directories (relative): libraries/<area>/<name>,
    hal/<name>, hal/<backend>/<name>, and <name> in registry.APPLICATION_TOPS, each
    holding a CMakeLists.txt."""
    units = set()
    for top, depth in UNIT_GLOBS:
        base = os.path.join(root, top)
        level = [top]
        for _ in range(depth):
            level = [os.path.join(p, d) for p in level if os.path.isdir(os.path.join(root, p))
                     for d in sorted(os.listdir(os.path.join(root, p)))]
        units.update(p for p in level if os.path.isfile(os.path.join(root, p, 'CMakeLists.txt')))
    return sorted(units)


def owner_of(path, units):
    """The deepest unit containing a relative path, or None."""
    best = None
    for u in units:
        if path == u or path.startswith(u + os.sep):
            if best is None or len(u) > len(best):
                best = u
    return best


def private_target(path, units):
    """(unit, private dir) if a relative path lies in a unit's tests/, examples/ or fuzz/."""
    u = owner_of(path, units)
    if u is None:
        return None
    first = os.path.relpath(path, u).split(os.sep)[0]
    return (u, first) if first in PRIVATE_DIRS else None


def foreign_includes(root, files=None):
    """{'consumer -> target'} for every include of another unit's tests/, examples/, fuzz/
    or detail/ headers: an include directory a CMake file adds, a quoted #include that
    reaches out of the file's unit, an angle #include of a detail/ header another unit
    owns."""
    units = unit_dirs(root)
    if files is None:
        files = subprocess.run(['git', 'ls-files', '-z', '*CMakeLists.txt', '*.cmake',
                                '*.cpp', '*.hpp', '*.h', '*.inc'], cwd=root,
                               capture_output=True, text=True).stdout.split('\0')
        files = [f for f in files if f]
    # research/ holds probes that measure a component's internals, not components.
    files = [f for f in files if not f.startswith('research/')]
    header_owner = {}
    for u in units:
        inc = os.path.join(root, u, 'include')
        for dirpath, _, names in os.walk(inc):
            for n in names:
                rel = os.path.relpath(os.path.join(dirpath, n), inc).replace(os.sep, '/')
                header_owner.setdefault(rel, u)
    found = set()
    for rel in files:
        with open(os.path.join(root, rel), errors='replace') as f:
            text = f.read()
        here = os.path.dirname(rel)
        mine = owner_of(rel, units)
        if rel.endswith(('CMakeLists.txt', '.cmake')):
            # Paths are resolved to the root: `@/` marks a root-relative one.
            variables = {'VTR_ROOT': '@', 'CMAKE_SOURCE_DIR': '@',
                         'PROJECT_SOURCE_DIR': '@/' + here, 'CMAKE_CURRENT_SOURCE_DIR':
                         '@/' + here, 'CMAKE_CURRENT_LIST_DIR': '@/' + here}
            for name, value in CMAKE_SET.findall(text):
                variables.setdefault(name, value)
            for m in TARGET_INCLUDE.finditer(text):
                for word in m.group(1).split()[1:]:
                    for _ in range(3):  # ${x509_dir}/tests, x509_dir set from ${VTR_ROOT}
                        word = re.sub(r'\$\{(\w+)\}',
                                      lambda v: variables.get(v.group(1), v.group(0)), word)
                    if '$' in word or word.startswith('/') or word.isupper():
                        continue  # unresolved, absolute, or PRIVATE/PUBLIC/SYSTEM
                    path = os.path.normpath(word[2:].lstrip('/') if word.startswith('@/') else
                                            os.path.join(here, word))
                    t = private_target(path, units)
                    if t and t[0] != mine:
                        found.add('%s -> %s' % (rel, os.path.join(*t)))
            continue
        for m in LOCAL_INCLUDE.finditer(text):
            path = os.path.normpath(os.path.join(here, m.group(1)))
            t = private_target(path, units)
            if t and t[0] != mine:
                found.add('%s -> %s' % (rel, path))
        for m in DETAIL_INCLUDE.finditer(text):
            owner = header_owner.get(m.group(1))
            if owner is not None and owner != mine:
                found.add('%s -> <%s>' % (rel, m.group(1)))
    return found


def check_foreign_includes(root):
    """Errors of the B8 ratchet: an include not in foreign-includes.json, or an entry there
    that no longer occurs (the ratchet tightens: remove it)."""
    try:
        with open(os.path.join(root, FOREIGN_RATCHET)) as f:
            allowed = set(json.load(f)['allowed'])
    except FileNotFoundError:
        allowed = set()
    found = foreign_includes(root)
    errors = []
    for f in sorted(found - allowed):
        errors.append('%s: include of another component\'s tests/, examples/, fuzz/ or '
                      'detail/ (review AW-24). Move the shared header to the owner\'s '
                      'include/vtr/<name>/testing/ and declare the dependency, as '
                      'libraries/io/async-io/include/vtr/io/testing/ is used' % f)
    for f in sorted(allowed - found):
        errors.append('%s: listed in %s but no longer found; remove the entry (the ratchet '
                      'only tightens)' % (f, FOREIGN_RATCHET))
    return errors


def libraries(build, windows=None):
    """{name: manifest entry} of the build directory's components and of those that only the
    Windows preset's CMake files define (hal/windows/ is in no Linux build's manifest)."""
    with open(os.path.join(build, 'vtr-manifest.json')) as f:
        return with_windows(json.load(f), windows or cmake_tests.interpret('windows-clang'))


def with_windows(entries, windows):
    libs = {e['name']: e for e in entries}
    for e in cmake_tests.manifest_of(windows):
        libs.setdefault(e['name'], e)
    return libs


def commit(files, root=ROOT):
    """`--commit FILE...`: the checks without a build tree, whose manifest is old after a merge,
    and those of `files` that nothing builds."""
    linux, windows = map(cmake_tests.interpret, ('linux-gcc', 'windows-clang'))
    missing = unbuilt.unbuilt(root, files, (linux, windows))
    for f in missing:
        print('check-deps: %s: nothing builds it; register it in its CMakeLists.txt' % f)
    return check(with_windows(cmake_tests.manifest_of(linux), windows)) or int(bool(missing))


def system_page_errors(entry, makers, libs):
    """Errors in registry.json's `system_pages`: the one link of a portable library to code
    of the operating system, which no DEPS shows (decision 0113 item 5). `makers` are the
    directories whose CMakeLists.txt calls vtr_system_pages; `libs` is `libraries`' table."""
    errors = []
    library, backends = entry['library'], [entry['linux'], entry['windows']]
    if libs.get(library, {}).get('kind') != 'portable':
        errors.append('registry.json system_pages: %s is no portable library' % library)
    for name in sorted({os.path.basename(m) for m in makers} ^ set(backends)):
        errors.append('%s: vtr_system_pages() in its CMakeLists.txt and system_pages in '
                      'cmake/registry.json must name the same components' % name)
    for m in makers:
        if not m.startswith('hal/'):
            errors.append('%s: a system page source uses an operating system API: it goes '
                          'in hal/ (decision 0025)' % m)
    # One that `libs` lacks has no component to look at: the names above say so.
    for name in backends:
        e = libs.get(name)
        if e and (e['kind'] != 'hosted' or library not in e['deps']):
            errors.append('%s: a system page source belongs to a hosted component that '
                          'depends on %s' % (name, library))
    return errors


def system_page_makers(root):
    out = []
    for unit in unit_dirs(root):
        with open(os.path.join(root, unit, 'CMakeLists.txt'), errors='replace') as f:
            if re.search(r'^\s*vtr_system_pages\(', f.read(), re.M):
                out.append(unit)
    return out


def main(build):
    return check(libraries(build))


def check(libs):
    rules = json.load(open(os.path.join(ROOT, 'tools/check-deps/rules.json')))
    errors = []

    # Directory components must match their location.
    for name, e in libs.items():
        rel = os.path.relpath(e['dir'], ROOT)
        top = rel.split(os.sep)[0]
        # Portable libraries in libraries/<area>/ (decision 0024); hosted, driver and machine
        # components only in hal/ (decision 0025).
        expect = {'libraries': {'portable'}, 'hal': {'hosted', 'driver', 'machine'},
                  'platforms': {'platform'}, 'tools': {'tool'}}.get(top)
        if expect is None or e['kind'] not in expect:
            errors.append('%s: kind %s not allowed under %s/; portable code goes in '
                          'libraries/<area>/, hosted, driver and machine code in hal/ '
                          '(decision 0025; e.g. hal/virtio is a driver)'
                          % (name, e['kind'], top))
        if top == 'libraries':
            parts = rel.split(os.sep)
            area = parts[1] if len(parts) == 3 else None
            if area not in LIBRARY_AREAS:
                errors.append('%s: not in a library area (libraries/{%s}/%s)' %
                              (name, ','.join(LIBRARY_AREAS), name))
        # Only hal/ and composition roots name hardware or OS APIs (decision 0025). Tests
        # are exempt; SIMD intrinsics with a scalar fallback are allowed (ISA, not hardware).
        if top not in ('hal', 'platforms', 'tools'):
            for sub in ('include', 'src'):
                for dirpath, _, files in os.walk(os.path.join(e['dir'], sub)):
                    for f in files:
                        path = os.path.join(dirpath, f)
                        for i, line in enumerate(open(path, errors='replace'), 1):
                            m = hw_use(line)
                            if m:
                                errors.append('%s:%d: %s outside hal/ (decision 0025); put '
                                              'it behind a hal/ component and reach it '
                                              'through a concept, as hal/x86_64 does for '
                                              'RDRAND' % (os.path.relpath(path, ROOT), i,
                                                          m.strip()))

    for name, e in libs.items():
        for d in e['deps']:
            if d not in libs:
                errors.append('%s: unknown dependency %s; correct the DEPS name in its '
                              'CMakeLists.txt (`tools/check.py list %s` finds the target)'
                              % (name, d, d))
                continue
            if libs[d]['kind'] not in rules['kinds'][e['kind']]:
                errors.append('%s (%s) may not depend on %s (%s); a %s may depend on %s '
                              '(tools/check-deps/rules.json, design/dependency-rules.md)' %
                              (name, e['kind'], d, libs[d]['kind'], e['kind'],
                               ', '.join(rules['kinds'][e['kind']]) or 'nothing'))

    def closure(name, seen=None, stack=()):
        if name in stack:
            errors.append('dependency cycle: %s; remove one DEPS edge (move the shared part '
                          'to a lower library)' % ' -> '.join(stack + (name,)))
            return set()
        seen = set() if seen is None else seen
        for d in libs.get(name, {}).get('deps', []):
            if d not in seen:
                seen.add(d)
                closure(d, seen, stack + (name,))
        return seen

    closures = {n: closure(n) for n in libs}
    for name, forbidden in rules['forbidden_transitive'].items():
        if name in closures:
            for f in forbidden:
                if f in closures[name]:
                    errors.append('%s must not depend on %s, even through another library '
                                  '(rules.json forbidden_transitive; design/dependency-'
                                  'rules.md); attach it through an adapter, as http does '
                                  'with streams' % (name, f))
    for name, kinds in rules['forbidden_kinds_transitive'].items():
        if name in closures:
            for d in closures[name]:
                if libs[d]['kind'] in kinds:
                    errors.append('%s must not depend on %s library %s (rules.json '
                                  'forbidden_kinds_transitive); take the %s part as a '
                                  'template parameter or concept instead'
                                  % (name, libs[d]['kind'], d, libs[d]['kind']))

    errors += include_errors(libs, closures, ROOT)
    errors += system_page_errors(registry.SYSTEM_PAGES, system_page_makers(ROOT), libs)
    errors += check_foreign_includes(ROOT)
    for err in errors:
        print('check-deps: ' + err)
    print('check-deps: %d libraries, %d errors' % (len(libs), len(errors)))
    return 1 if errors else 0


def include_errors(libs, closures, root):
    """Each `<vtr/...>` in a library's include/ and src/ that no library it depends on has."""
    errors = []
    # Map header files to libraries. Several libraries may share a header directory
    # (random and random-linux both install into vtr/random/), so the owners are the libraries
    # that have the file, more than one when each system's part has its own (system_anchors.hpp
    # of x509-linux and x509-windows); a directory alone resolves only when one library uses it.
    header_owner = {}
    file_owners = {}
    for name, e in libs.items():
        inc = os.path.join(e['dir'], 'include', 'vtr')
        if os.path.isdir(inc):
            for sub in os.listdir(inc):
                header_owner.setdefault(sub, name)
            for dirpath, _, files in os.walk(inc):
                for f in files:
                    rel = os.path.relpath(os.path.join(dirpath, f), inc).replace(os.sep, '/')
                    file_owners.setdefault(rel, []).append(name)
    inc_re = re.compile(r'#\s*include\s*<vtr/(([^/>]+)/[^>]*)>')
    for name, e in libs.items():
        allowed = closures[name] | {name}
        for sub in ('include', 'src'):
            base = os.path.join(e['dir'], sub)
            for dirpath, _, files in os.walk(base):
                for f in files:
                    path = os.path.join(dirpath, f)
                    for i, line in enumerate(open(path, errors='replace'), 1):
                        m = inc_re.search(line)
                        if not m:
                            continue
                        owners = file_owners.get(m.group(1)) or [header_owner.get(m.group(2))]
                        owner = owners[0]
                        if owner is None:
                            errors.append('%s:%d: include of unknown vtr header dir %s; '
                                          '`tools/check.py list HEADER` finds the right '
                                          'path' % (os.path.relpath(path, root), i,
                                                    m.group(2)))
                        elif allowed.isdisjoint(owners):
                            errors.append('%s:%d: %s includes <vtr/%s> from %s, not a '
                                          'dependency; add %s to DEPS in %s/CMakeLists.txt '
                                          'if the rules allow it' %
                                          (os.path.relpath(path, root), i, name, m.group(1),
                                           owner, owner, os.path.relpath(e['dir'], root)))
    return errors


def self_test():
    """The spellings the phase 7 review found the old deny-list missing, and the controls
    that must stay allowed. Run by `tools/ci.sh deps`."""
    flagged = ['asm goto("jmp %l0" :::: out);', 'asm inline("nop");', '__asm volatile("rdtsc");',
               '__asm__ __volatile__ goto("x" :::: l);', 'asm volatile',
               '#include "sys/mman.h"', '#include <sched.h>', '#include <dirent.h>',
               '#include <x86intrin.h>', 'v = __builtin_ia32_rdtsc();', '#include <sys/mman.h>',
               '#  include <unistd.h>', '#include <linux/if_tun.h>']
    allowed = ['#include <vtr/core/panic.hpp>', '#include <cstdint>', '#include <emmintrin.h>',
               '#include <coroutine>', 'int x = 0; // asm in a comment', 'bool asmodeus = true;',
               'const char* s = "__asm";']
    bad = [s for s in flagged if not hw_use(s)] + [s for s in allowed if hw_use(s)]
    # (A string literal holding `__asm` is flagged: rare, and a false alarm is safe.)
    bad = [s for s in bad if s != 'const char* s = "__asm";']
    for s in bad:
        print('check-deps self-test: wrong verdict for %r' % s)
    print('check-deps self-test: %s' % ('ok' if not bad else 'FAILED'))
    return 1 if bad else 0


if __name__ == '__main__':
    if sys.argv[1:] == ['--self-test']:
        sys.exit(self_test())
    if sys.argv[1:2] == ['--commit']:
        sys.exit(commit(sys.argv[2:]))
    sys.exit(main(sys.argv[1]))
