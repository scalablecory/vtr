#!/usr/bin/env python3
"""Every no-OS compile command defines __GXX_MERGED_TYPEINFO_NAMES=1 (in `ci.sh deps`).

    typeinfo_names.py [BUILD_DIR ...]

A no-OS image is one static program whose linker merges each type-info name, and
`vtr_profile` tells <typeinfo> so: `std::type_info::operator==` then compares the names'
addresses inline. A translation unit compiled without the define gets a second inline
`operator==` that compares the names' characters, and the two agree only while every
name is merged (libraries/core/cxxabi's README, "Known hazards"). Every compile command
of a no-OS tree must therefore carry it.

With no argument, every configured tree under build/ whose CMakeCache.txt says
VTR_FREESTANDING:BOOL=ON is read, through its compile_commands.json. Prints one line per
command without the define and exits 1; exits 0 with a count otherwise. A tree with no
compile database is reported and skipped (it was never built).
"""
import json
import os
import shlex
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFINE = '__GXX_MERGED_TYPEINFO_NAMES=1'


def freestanding(tree):
    try:
        with open(os.path.join(tree, 'CMakeCache.txt'), encoding='utf-8') as f:
            return any(line.strip() == 'VTR_FREESTANDING:BOOL=ON' for line in f)
    except OSError:
        return False


def no_os_trees(build):
    if not os.path.isdir(build):
        return []
    return sorted(os.path.join(build, d) for d in os.listdir(build)
                  if freestanding(os.path.join(build, d)))


def arguments(entry):
    if 'arguments' in entry:
        return entry['arguments']
    return shlex.split(entry.get('command', ''))


def defines(args):
    """The -D values of a compile command, in both spellings (-DX and -D X)."""
    out = set()
    for i, a in enumerate(args):
        if a == '-D' and i + 1 < len(args):
            out.add(args[i + 1])
        elif a.startswith('-D'):
            out.add(a[2:])
    return out


def missing(tree):
    """The source files of tree's compile commands without the define; None without a
    compile database."""
    path = os.path.join(tree, 'compile_commands.json')
    if not os.path.isfile(path):
        return None
    with open(path, encoding='utf-8') as f:
        entries = json.load(f)
    return [e.get('file', '?') for e in entries if DEFINE not in defines(arguments(e))], len(entries)


def main(argv):
    trees = argv or no_os_trees(os.path.join(ROOT, 'build'))
    bad = checked = 0
    for tree in trees:
        found = missing(tree)
        if found is None:
            print('typeinfo-names: %s: no compile_commands.json (not built), skipped' % tree)
            continue
        files, count = found
        checked += count
        for f in files:
            print('typeinfo-names: %s: %s is compiled without -D%s: build it with vtr_profile'
                  % (os.path.basename(tree), os.path.relpath(f, ROOT), DEFINE))
        bad += len(files)
    if bad:
        return 1
    print('typeinfo-names: %d compile commands in %d no-OS trees define %s'
          % (checked, len(trees), DEFINE))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
