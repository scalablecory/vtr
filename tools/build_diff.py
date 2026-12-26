#!/usr/bin/env python3
"""Which programs and libraries link or compile something in one tree and not in another:

    tools/build_diff.py PRESET [PATTERN] [--base REV] [--to REV] [--all]

For a change of cmake/ or of a CMakeLists.txt, whose effect is in no diff: a program that no longer
links a file still builds, and its tests may pass. It configures PRESET at REV (where the branch
left origin/main) and in this checkout (or at the commit --to), builds nothing, and compares what
each program is made from: its sources, the libraries it links, and the words of its compile and
link commands. What came (+) or went (-) has a line with the programs that it came to or went
from, together with what else came to the same ones:

    - source hal/x/guard.cpp   2 program(s): a_test, b_test

PATTERN is a regular expression for the names of programs. A line names eight, and all of them
with --all. The order of the words is not compared, nor what a custom command does.

Exit: 0 no difference, 1 a difference, 2 a tree that could not be configured."""
import argparse
import collections
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import build_at  # noqa: E402
import check  # noqa: E402
import merge_base  # noqa: E402

BUILD = re.compile(r'build ((?:[^:$]|\$.)+): (\w+?)__')
SHOWN = 8
ORDER = ('source', 'links', 'compiles with', 'link word')


def parse(text, root):
    """{program or library: {('source', PATH), ('links', LIBRARY), ('compiles with', WORD), ('link
    word', WORD)}} of a build.ninja's `text`, paths relative to the checkout `root`."""
    objects, linked = {}, {}
    text = text.replace('$\n', '').replace(os.path.realpath(root) + '/', '').replace(
        root + '/', '')
    for block in re.split(r'\n(?=build )', text):
        head, *rest = block.split('\n')
        m = BUILD.match(head)
        if not m:
            continue
        inputs = head[m.end():].split('|')[0].split()[1:]
        named = dict(line.strip().split(' = ', 1) for line in rest
                     if line.startswith('  ') and ' = ' in line)

        def words(*names):
            return [w for n in names for w in named.get(n, '').split()]
        out, rule = m.group(1).split()[0], m.group(2)
        if rule.endswith('_COMPILER'):
            objects[out] = {('source', f) for f in inputs[:1]} | {
                ('compiles with', w) for w in words('DEFINES', 'FLAGS', 'INCLUDES')}
        elif rule.endswith('_LINKER'):
            linked[out] = (inputs, {('links', w) for w in words('LINK_LIBRARIES')} | {
                ('link word', w) for w in words('LINK_FLAGS')})
    return {out: links.union(*(objects.get(o, {('source', o)}) for o in inputs))
            for out, (inputs, links) in linked.items()}


def difference(before, after, pattern=''):
    """([programs that are new], [that are gone], {(sign, kind, what): [programs]})."""
    rx = re.compile(pattern)
    before, after = ({n: w for n, w in side.items() if rx.search(os.path.basename(n))}
                     for side in (before, after))
    changed = collections.defaultdict(list)
    for name in sorted(set(before) & set(after)):
        for sign, some in (('-', before[name] - after[name]), ('+', after[name] - before[name])):
            for thing in some:
                changed[(sign, *thing)].append(name)
    return sorted(set(after) - set(before)), sorted(set(before) - set(after)), dict(changed)


def report(new, gone, changed, whole=False, out=print):
    """Prints the difference; whether there is one."""
    def few(some):
        cut = len(some) if whole else SHOWN
        return ', '.join(some[:cut]) + (
            ', and %d more (--all)' % (len(some) - cut) if len(some) > cut else '')

    def names(some):
        return '%d program(s): %s' % (len(some), few([os.path.basename(n) for n in some]))
    for sign, some in (('-', gone), ('+', new)):
        if some:
            out('%s built: %s' % (sign, names(some)))
    together = collections.defaultdict(list)
    for (sign, kind, what), some in changed.items():
        together[ORDER.index(kind), sign == '+', tuple(some)].append(what)
    for (kind, came, some), what in sorted(together.items()):
        out('%s %s %s   %s' % ('+' if came else '-', ORDER[kind], few(sorted(what)), names(some)))
    return bool(new or gone or changed)


def configured(preset, rev, root, base=None):
    """parse() of PRESET's build.ninja at the commit REV, in a temporary worktree, or in this
    checkout when it is None. build_at.Failed when it cannot be configured."""
    logs = os.path.join(root, 'build', 'logs')
    if rev:
        with build_at.worktree(rev, root, base) as (sha, tree):
            if preset not in build_at.presets(tree):
                raise build_at.Failed('%s has no preset %s' % (sha[:12], preset))
            return made(preset, tree, os.path.join(
                logs, 'build_diff-%s-%s.log' % (preset, sha[:12])), sha[:12])
    check.drop_foreign_cache(os.path.join(root, 'build', preset), root)
    return made(preset, root, os.path.join(logs, 'build_diff-%s.log' % preset), 'this checkout')


def made(preset, tree, log, where):
    os.makedirs(os.path.dirname(log), exist_ok=True)
    status, text, _ = check.run(['cmake', '--preset', preset], log, cwd=tree, contained=True)
    if status:
        raise build_at.Failed('configure of %s failed' % where, log,
                              check.compiler_errors(text) or text.strip().splitlines()[-3:])
    with open(os.path.join(tree, 'build', preset, 'build.ninja'), encoding='utf-8') as f:
        return parse(f.read(), tree)


def main(argv=None, root=ROOT, base=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('preset')
    ap.add_argument('pattern', nargs='?', default='')
    ap.add_argument('--base', metavar='REV')
    ap.add_argument('--to', metavar='REV')
    ap.add_argument('--all', action='store_true')
    a = ap.parse_args(argv)
    try:
        re.compile(a.pattern)
    except re.error as e:
        ap.error('PATTERN: %s' % e)
    try:
        rev = merge_base.base_revision(root, a.base)[0]
        before, after = (configured(a.preset, r, root, base) for r in (rev, a.to))
    except LookupError as e:
        print('[FAIL] %s' % e)
        return 2
    except build_at.Failed as e:
        print('[FAIL] %s%s' % (e.why, ' (%s)' % e.log if e.log else ''))
        for line in e.excerpt:
            print('    ' + line)
        return 2
    differs = report(*difference(before, after, a.pattern), a.all)
    print('build_diff: %s, %s against %s: %d and %d program(s) and libraries%s' % (
        a.preset, a.to or 'this checkout', rev[:12], len(after), len(before),
        '' if differs else ', no difference'))
    return int(differs)


if __name__ == '__main__':
    sys.exit(main())
