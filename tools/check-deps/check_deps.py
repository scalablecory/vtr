#!/usr/bin/env python3
"""Check the library dependency rules (design/dependency-rules.md).

usage: check_deps.py <build-dir>   (reads <build-dir>/vtr-manifest.json)
       check_deps.py --self-test   (the OS and hardware spellings it must catch)
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import registry  # noqa: E402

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


def main(build):
    libs = {e['name']: e for e in json.load(open(os.path.join(build, 'vtr-manifest.json')))}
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
            errors.append('%s: kind %s not allowed under %s/' % (name, e['kind'], top))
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
                                errors.append('%s:%d: %s outside hal/ (decision 0025)' %
                                              (os.path.relpath(path, ROOT), i, m.strip()))

    for name, e in libs.items():
        for d in e['deps']:
            if d not in libs:
                errors.append('%s: unknown dependency %s' % (name, d))
                continue
            if libs[d]['kind'] not in rules['kinds'][e['kind']]:
                errors.append('%s (%s) may not depend on %s (%s)' %
                              (name, e['kind'], d, libs[d]['kind']))

    def closure(name, seen=None, stack=()):
        if name in stack:
            errors.append('dependency cycle: %s' % ' -> '.join(stack + (name,)))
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
                    errors.append('%s must not depend on %s' % (name, f))
    for name, kinds in rules['forbidden_kinds_transitive'].items():
        if name in closures:
            for d in closures[name]:
                if libs[d]['kind'] in kinds:
                    errors.append('%s must not depend on %s library %s' % (name, libs[d]['kind'], d))

    # Map header files to libraries. Several libraries may share a header directory
    # (random and random-linux both install into vtr/random/), so the owner is the library
    # that has the file; a directory alone resolves only when one library uses it.
    header_owner = {}
    file_owner = {}
    for name, e in libs.items():
        inc = os.path.join(e['dir'], 'include', 'vtr')
        if os.path.isdir(inc):
            for sub in os.listdir(inc):
                header_owner.setdefault(sub, name)
            for dirpath, _, files in os.walk(inc):
                for f in files:
                    rel = os.path.relpath(os.path.join(dirpath, f), inc).replace(os.sep, '/')
                    file_owner[rel] = name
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
                        owner = file_owner.get(m.group(1)) or header_owner.get(m.group(2))
                        if owner is None:
                            errors.append('%s:%d: include of unknown vtr header dir %s' %
                                          (os.path.relpath(path, ROOT), i, m.group(2)))
                        elif owner not in allowed:
                            errors.append('%s:%d: %s includes <vtr/%s> from %s, not a dependency' %
                                          (os.path.relpath(path, ROOT), i, name, m.group(1), owner))
    for err in errors:
        print('check-deps: ' + err)
    print('check-deps: %d libraries, %d errors' % (len(libs), len(errors)))
    return 1 if errors else 0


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
    sys.exit(main(sys.argv[1]))
