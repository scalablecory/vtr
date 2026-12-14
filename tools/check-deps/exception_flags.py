#!/usr/bin/env python3
"""No build file or script outside cmake/ turns exceptions or RTTI off (in `ci.sh deps`).

    exception_flags.py [FILE ...]

Decision 0096 turns exceptions and RTTI on in every build, through `vtr_profile` and
the toolchain files in cmake/. A flag list of its own elsewhere (a Python asm check, a
package test's consumer, a benchmark's compile line, a source file's COMPILE_OPTIONS)
that turns them off again compiles the tree's headers in a mode no build uses: clang
refuses a template's `throw` at its definition there, and the failure appears only in
that one test, late (the 13j E8 boundary self-review: four such users, found after the
gates).

Scans the tracked CMake files (CMakeLists.txt, *.cmake), scripts (*.py, *.sh) and JSON
outside cmake/, plan/, research/ and design/ (or the FILEs given) for the two flags. A
comment line (starting with `#`) is not code and is skipped. A use with a reason is
allowed: the line itself, or the comment lines directly above it, carry
`exceptions-off: <reason>`. Prints one line per other use (`path:line: text`) and exits
1; exits 0 with a count of files scanned otherwise.
"""
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# Spelled in two pieces so this file does not hold the flags it looks for.
FLAG = re.compile('-fno-' + r'(exceptions|rtti)\b')
REASON = re.compile(r'exceptions-off:\s*\S')
EXCLUDED_DIRS = ('cmake/', 'plan/', 'research/', 'design/')


def scanned(path):
    """Whether a tracked path is a build file or script this check reads."""
    if path.startswith(EXCLUDED_DIRS):
        return False
    name = os.path.basename(path)
    return name == 'CMakeLists.txt' or name.endswith(('.cmake', '.py', '.sh', '.json'))


def findings(path, lines):
    """`path:line: text` for each use of the flags in `lines` that has no reason."""
    out = []
    for i, line in enumerate(lines):
        if not FLAG.search(line) or line.lstrip().startswith('#'):
            continue
        if REASON.search(line):
            continue
        j = i - 1
        reason = False
        while j >= 0 and lines[j].lstrip().startswith('#'):
            if REASON.search(lines[j]):
                reason = True
                break
            j -= 1
        if not reason:
            out.append('%s:%d: %s' % (path, i + 1, line.strip()[:100]))
    return out


def tracked(root=ROOT):
    p = subprocess.run(['git', 'ls-files'], cwd=root, capture_output=True, text=True,
                       check=True)
    return [f for f in p.stdout.splitlines() if scanned(f)]


def main(argv):
    files = argv or tracked()
    problems = []
    for f in files:
        try:
            with open(os.path.join(ROOT, f), encoding='utf-8') as fh:
                lines = fh.read().splitlines()
        except (OSError, UnicodeDecodeError):
            continue
        problems += findings(f, lines)
    for p in problems:
        print(p)
    if problems:
        print('exception_flags: %d use(s) of the flags turning exceptions or RTTI off '
              'outside cmake/ with no "exceptions-off: <reason>" comment (decision 0096)'
              % len(problems))
        return 1
    print('exception_flags: ok (%d files)' % len(files))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
