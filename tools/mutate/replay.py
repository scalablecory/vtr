#!/usr/bin/env python3
"""Does `mutate.py --since` select the entries whose verdict really changed? Replays the
recorded ones, tools/mutate/history.json, against this checkout's rules (reasons.py).

    tools/mutate/replay.py [--counts]

history.json holds, per entry whose recorded verdict changed on a branch, the commits
`base` (where it had the old one, `was`) and `head` (where the new one is recorded), its
spec, and its file, from and test at `base`. For each range the tree of `head` is unpacked
(git archive) into a temporary directory and every such entry, as it was at `base`, is asked
for its reasons. It must be selected by `--since base` at `head`, where an edit of the entry
itself (another test, usually) counts too; one with "all_inputs": true, whose cause was in
another part of the program, by the rule of `--all-inputs`. Of the 19 that --since selects,
one rests on that edit alone: netstack's `stack_tcp.cpp` at 525d60457, where the rules for
changed files say "elsewhere" (what changed was in another file of the program). --counts
also prints how many old entries of the range's specs each selection takes. Exit 1 when an
entry is not selected as it says. It needs the repository's history and builds nothing
(25 s); tools/tests/test_mutation_history.py runs it when the rules changed since main.
"""
import argparse
import collections
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.dirname(HERE))
from mutate import reasons  # noqa: E402
from mutate import since  # noqa: E402
from mutate import spec as specs  # noqa: E402

# What no rule reads, most of the tree's size.
SKIP = [':(exclude,glob)**/*corpus*/**', ':(exclude)plan', ':(exclude)research',
        ':(exclude)hardware', ':(exclude)design']


def git(*args):
    return subprocess.run(['git', *args], cwd=ROOT, capture_output=True, text=True, check=True,
                          errors='replace').stdout


def unpack(rev, into):
    archive = subprocess.Popen(['git', 'archive', rev, '--', *SKIP], cwd=ROOT,
                               stdout=subprocess.PIPE)
    subprocess.run(['tar', 'x', '-C', into], stdin=archive.stdout, check=True)
    archive.stdout.close()
    if archive.wait():
        raise SystemExit('replay: git archive %s failed' % rev)


def key(m):
    return m.get('file'), m.get('from'), m.get('test')


def same_oracle(a, b):
    """Whether two entries differ in no more than what is recorded of their verdict."""
    drop = ('expect', 'why')
    return {k: v for k, v in a.items() if k not in drop} == \
        {k: v for k, v in b.items() if k not in drop}


def replay(base, head, cases, counts):
    """The lines of the range's problems; prints a line per entry."""
    problems = []
    with tempfile.TemporaryDirectory() as root:
        unpack(head, root)
        changed = git('diff', '--name-only', '--no-renames', base, head).splitlines()
        change = reasons.Change(root, set(changed), since.text_at_commit(base, ROOT),
                                specs.ctest_tables(root),
                                lambda: git('ls-tree', '-r', '--name-only', head).splitlines())
        for spec in sorted({c['spec'] for c in cases}):
            # The entries as they were: a person edits one (its test, its "expect") only
            # after the selection has shown it.
            old = json.loads(git('show', '%s:%s' % (base, spec)))
            now = json.loads(specs.read_text(os.path.join(root, spec)))
            for c in (c for c in cases if c['spec'] == spec):
                m = next(m for m in old if key(m) == key(c)
                         and (m.get('expect') == 'survives') == (c['was'] == 'survived'))
                why = change.reasons(m)
                if not any(same_oracle(m, n) for n in now):
                    why.add('entry')  # edited in the same branch: selected for that as well
                want = {'elsewhere'} if c.get('all_inputs') else set(reasons.RUN)
                ok = bool(why & want)
                print('%s %s %s: %s (%s)' % ('ok  ' if ok else 'LOST', head,
                                             os.path.basename(c['file']),
                                             c['from'].strip().splitlines()[0][:44],
                                             ', '.join(sorted(why)) or 'no reason'))
                if not ok:
                    problems.append('%s %s is not selected' % (head, c['file']))
            if counts:
                n = collections.Counter()
                for m in now:
                    if m in old:
                        why = change.reasons(m)
                        n['since'] += bool(why & set(reasons.RUN))
                        n['all'] += bool(why & {*reasons.RUN, 'elsewhere'})
                        n['old'] += 1
                print('    %s: of %d old entries, --since %d, --all-inputs %d' % (
                    spec, n['old'], n['since'], n['all']))
    sys.stdout.flush()
    return problems


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--counts', action='store_true')
    a = ap.parse_args()
    ranges = {}
    for c in json.loads(specs.read_text(os.path.join(HERE, 'history.json'))):
        ranges.setdefault((c['base'], c['head']), []).append(c)
    problems = []
    for (base, head), cases in ranges.items():
        problems += replay(base, head, cases, a.counts)
    for p in problems:
        print('replay: ' + p)
    print('replay: %d entries in %d ranges, %d problem(s)' % (
        sum(map(len, ranges.values())), len(ranges), len(problems)))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
