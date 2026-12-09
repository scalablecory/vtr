#!/usr/bin/env python3
"""Check the library dependency rules (design/dependency-rules.md).

usage: check_deps.py <build-dir>   (reads <build-dir>/vtr-manifest.json)
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# Keep in step with VTR_LIBRARY_AREAS in cmake/vtr.cmake.
LIBRARY_AREAS = ('core', 'io', 'net', 'platform', 'time')
# OS and hardware interfaces (decision 0025): only hal/ and composition roots use them.
HW_INCLUDE = re.compile(r'#\s*include\s*<(?:sys/|linux/|asm/|netinet/|arpa/|net/if|'
                        r'unistd\.h|fcntl\.h|poll\.h|pthread\.h|signal\.h|termios\.h|'
                        r'dlfcn\.h|cpuid\.h|x86gprintrin\.h|ia32intrin\.h)[^>]*>')
HW_ASM = re.compile(r'\b(?:asm|__asm__)\s*(?:volatile|__volatile__)?\s*\(')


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
                            m = HW_INCLUDE.search(line) or HW_ASM.search(line)
                            if m:
                                errors.append('%s:%d: %s outside hal/ (decision 0025)' %
                                              (os.path.relpath(path, ROOT), i, m.group(0).strip()))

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


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
