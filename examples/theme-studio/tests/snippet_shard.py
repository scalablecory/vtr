#!/usr/bin/env python3
"""Hands the snippets of the studio (snippets.txt) to a compiler.

    snippet_shard.py write SNIPPETS K/N OUT.cpp
    snippet_shard.py refuse SNIPPETS K/N -- COMPILER FLAG...

`write` puts every N-th snippet that has no faults in a test program: each in a namespace of
its own, unchanged, with a case that compares the colors that the compiler gave it with the
ones that the studio shows for its link. `refuse` compiles every N-th snippet that has faults
as a file of its own and passes when the compiler refuses it for as many reasons as the studio
gives; shard 1 also compiles the first snippet alone, which has to pass."""
import re
import subprocess
import sys

HEAD = '''// Written by snippet_shard.py from snippets.txt.
#include <vtr/testing/testing.hpp>
#include <vtr/theme/checked.hpp>

#include "compiled_colors.hpp"
'''
CASE = '''
namespace snippet_%(at)d {
%(code)s}
TEST_CASE("%(link)s") {
  check_colors<std::remove_const_t<decltype(snippet_%(at)d::colors)>,
               snippet_%(at)d::look.widest()>("%(link)s");
}
'''


def read(path):
    """[(faults, link, code)] of snippets.txt."""
    out = []
    with open(path, encoding='ascii') as f:
        for entry in f.read().split('@ ')[1:]:
            head, code = entry.split('\n', 1)
            faults, link = head.split(' ')
            out.append((int(faults), link, code))
    return out


def shard(entries, which):
    k, n = (int(part) for part in which.split('/'))
    return entries[k - 1::n]


def write(snippets, which, out):
    chosen = shard([each for each in read(snippets) if each[0] == 0], which)
    with open(out, 'w', encoding='ascii') as f:
        f.write(HEAD)
        for at, (_, link, code) in enumerate(chosen):
            f.write(CASE % {'at': at, 'link': link, 'code': code})
    return 0


def reasons(text):
    """How many findings a compiler's output names: after "light theme: " or "light theme for P3
    screens: ", one on each line, up to the line of the source that the compiler shows. One that
    several kinds of screen have is one, as in the studio's notes: the same roles and the same
    kind of measure, whatever the colors and the numbers."""
    named = {'light': set(), 'dark': set()}
    more = {'light': 0, 'dark': 0}
    pattern = r'(light|dark) theme(?: for [^:\n]+ screens)?: (.*(?:\n  [a-z].*)*)'
    for form, found in re.findall(pattern, text):
        for line in found.split('\n'):
            if rest := re.fullmatch(r'  and (\d+) more', line):
                more[form] = max(more[form], int(rest.group(1)))
                continue
            bare = re.sub(r'#[0-9a-f]{6}|oklch\([^)]*\)|\d+\.\d+', '', line.strip())
            roles, _, measure = bare.partition(':')
            named[form].add((' '.join(roles.split()), measure.split()[:1][0] if measure else ''))
    return sum(len(each) for each in named.values()) + sum(more.values())


def compile_alone(command, code):
    done = subprocess.run([*command, '-fsyntax-only', '-x', 'c++', '-'], input=code, text=True,
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, check=False)
    return done.returncode == 0, done.stderr


def refuse(snippets, which, command):
    entries = read(snippets)
    failed = 0
    if which.startswith('1/'):
        compiled, said = compile_alone(command, entries[0][2])
        if not compiled or entries[0][0] != 0:
            print(f'FAILED: the first snippet does not compile alone\n{said}')
            failed += 1
    chosen = shard([each for each in entries if each[0] != 0], which)
    if not chosen:
        print('FAILED: no snippet in this shard')
        failed += 1
    for faults, link, code in chosen:
        compiled, said = compile_alone(command, code)
        got = 0 if compiled else reasons(said)
        verdict = 'ok' if got == faults else 'FAILED'
        print(f'{verdict}: {got} reasons, the studio has {faults}: {link}')
        if got != faults:
            print(said)
            failed += 1
    return 1 if failed else 0


def main(argv):
    if len(argv) == 4 and argv[0] == 'write':
        return write(*argv[1:])
    if len(argv) > 4 and argv[0] == 'refuse' and argv[3] == '--':
        return refuse(argv[1], argv[2], argv[4:])
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
