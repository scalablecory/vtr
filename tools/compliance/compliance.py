#!/usr/bin/env python3
"""Query and check the compliance matrices in research/protocols/compliance/.

  compliance.py show SPEC [PATTERN] [--status WORD]   rows of one matrix, one line each
  compliance.py summary                               status counts per matrix
  compliance.py check [SPEC ...] [--limit N]          do the rows' claims hold up?

SPEC is a file stem or its number (`rfc9293`, `9293`, `virtio`). PATTERN is a
case-insensitive regex matched against the whole row (`show 9293 'zero|probe'`,
`show 1122 '^3\\.2\\.2'` for a section). Use `show` instead of printing a matrix.

`check` reports, per row (plan/rules.md, "What implemented means"):
  no-test       the status claims the requirement (met, implemented) and no test is cited
  missing-test  a quoted test-case name that is no TEST_CASE in the tree
  missing-name  a backticked test, target or symbol that names nothing in the tree
  bad-status    a status outside the vocabulary
It cannot tell whether a cited test exercises the requirement; that is the reviewer's job.
The exit status is 1 if anything is reported.
"""
import argparse
import glob
import json
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
DIR = os.path.join(ROOT, 'research', 'protocols', 'compliance')

CLAIMS = ('met', 'implemented')
VOCABULARY = CLAIMS + ('partial', 'untested', 'deferred', 'not offered', 'unmet', 'deviation',
                       'n/a', 'not done')


def matrices(specs=None):
    files = sorted(f for f in glob.glob(os.path.join(DIR, '*.md'))
                   if os.path.basename(f) != 'README.md')
    if not specs:
        return files
    picked = []
    for s in specs:
        hit = [f for f in files if s.lower() in os.path.basename(f).lower()]
        if not hit:
            sys.exit('no matrix matches %r; have: %s' % (
                s, ', '.join(os.path.basename(f)[:-3] for f in files)))
        picked += hit
    return picked


def rows(path):
    """Yields (line number, {column: cell}) for each table row; columns from the header."""
    cols = None
    for n, line in enumerate(open(path, errors='replace'), 1):
        if not line.startswith('|'):
            cols = None if not line.strip() else cols
            continue
        cells = [c.strip() for c in re.split(r'(?<!\\)\|', line.strip().strip('|'))]
        if cols is None:
            cols = [c.lower() for c in cells]
            continue
        if all(re.fullmatch(r':?-+:?', c) for c in cells):
            continue
        if 'status' not in cols or len(cells) != len(cols):
            continue
        yield n, dict(zip(cols, cells))


def status_word(status):
    s = status.lower()
    for w in sorted(VOCABULARY, key=len, reverse=True):
        if s.startswith(w):
            return w
    return None


def evidence(row):
    """(test cell text, code cell text) across the column layouts in use."""
    test = row.get('test', row.get('test or code', ''))
    return test, row.get('code', '')


def brief(row, width):
    keys = [k for k in row if k not in ('#', 'status', 'code', 'test', 'test or code',
                                        'requirement', 'behaviour', 'level')]
    what = row.get('requirement', row.get('behaviour', ''))
    head = '#%s %s %s' % (row.get('#', '?'), ' '.join(row[k] for k in keys), row.get('level', ''))
    test, _ = evidence(row)
    text = '%s | %s | %s | %s' % (head.strip(), what, row['status'], test or '(no test)')
    return text if len(text) <= width else text[:width - 1] + '…'


def cmd_show(a):
    rx = re.compile(a.pattern, re.I) if a.pattern else None
    shown = 0
    for path in matrices([a.spec]):
        print(os.path.relpath(path, ROOT))
        for n, row in rows(path):
            line = ' | '.join(row.values())
            keyed = ' '.join(v for k, v in row.items() if k != '#')
            if rx and not (rx.search(line) or rx.search(keyed)):
                continue
            if a.status and not row['status'].lower().startswith(a.status.lower()):
                continue
            print('  %d: %s' % (n, brief(row, a.width)))
            shown += 1
    if not shown:
        print('  no row matches')
    return 0


def cmd_summary(_):
    total = {}
    for path in matrices():
        counts = {}
        for _, row in rows(path):
            w = status_word(row['status']) or 'other'
            counts[w] = counts.get(w, 0) + 1
            total[w] = total.get(w, 0) + 1
        print('%-14s %s' % (os.path.basename(path)[:-3],
                            ', '.join('%s %d' % kv for kv in sorted(counts.items()))))
    print('%-14s %s' % ('total', ', '.join('%s %d' % kv for kv in sorted(total.items()))))
    return 0


def tree_names():
    """(test-case names, every identifier and file stem in the sources, ctest test names)."""
    files = subprocess.run(['git', 'ls-files', '*.cpp', '*.hpp', '*.py', '*.c', '*.sh',
                            '*CMakeLists.txt', '*.cmake'], cwd=ROOT, capture_output=True,
                           text=True).stdout.split()
    cases, idents = [], set()
    for f in files:
        idents.add(os.path.splitext(os.path.basename(f))[0])
        text = open(os.path.join(ROOT, f), errors='replace').read()
        # clang-format moves a long name to the next line or splits it into adjacent
        # literals; join them as the compiler does.
        for m in re.finditer(r'TEST_CASE\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\)', text):
            cases.append(''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))))
        idents.update(re.findall(r'[A-Za-z_]\w*', text))
    tests = set()
    if os.path.exists(os.path.join(ROOT, 'build', 'linux-gcc', 'build.ninja')):
        p = subprocess.run(['ctest', '--preset', 'linux-gcc', '--show-only=json-v1'], cwd=ROOT,
                           capture_output=True, text=True)
        if p.returncode == 0:
            tests = {t['name'] for t in json.loads(p.stdout).get('tests', [])}
    return cases, idents, tests


def cmd_check(a):
    cases, idents, tests = tree_names()
    lowered = [c.lower() for c in cases]
    found = 0
    for path in matrices(a.specs):
        problems = []
        for n, row in rows(path):
            word = status_word(row['status'])
            test, code = evidence(row)
            if word is None:
                problems.append((n, row, 'bad-status', row['status'][:60]))
            quoted = re.findall(r'"([^"]+)"', test)
            for q in quoted:
                if not any(q.lower() in c for c in lowered):
                    problems.append((n, row, 'missing-test', '"%s"' % q[:80]))
            for cell in (test, code):
                for tick in re.findall(r'`([^`]+)`', cell):
                    for name in re.findall(r'[A-Za-z_]\w*', tick):
                        if name not in idents and name not in tests:
                            problems.append((n, row, 'missing-name', '`%s`' % tick[:60]))
                            break
            # A quoted test case, or a backticked test target, fuzz target or test script.
            if word in CLAIMS and not quoted and not re.search(r'`[\w.]*(test|fuzz)[\w.]*`', test):
                problems.append((n, row, 'no-test', row['status'][:60]))
        if not problems:
            continue
        found += len(problems)
        kinds = {}
        for p in problems:
            kinds[p[2]] = kinds.get(p[2], 0) + 1
        print('%s: %s' % (os.path.relpath(path, ROOT),
                          ', '.join('%d %s' % (v, k) for k, v in sorted(kinds.items()))))
        for n, row, kind, detail in problems[:a.limit]:
            what = row.get('requirement', row.get('behaviour', ''))[:70]
            print('  %d: #%s %-12s %s | %s' % (n, row.get('#', '?'), kind, what, detail))
        if len(problems) > a.limit:
            print('  (%d more; --limit N or name the matrix)' % (len(problems) - a.limit))
    if not tests:
        print('note: build/linux-gcc is not configured; ctest target names were not checked')
    print('compliance check: %s' % ('%d problem(s)' % found if found else 'ok'))
    return 1 if found else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    s = sub.add_parser('show')
    s.add_argument('spec')
    s.add_argument('pattern', nargs='?')
    s.add_argument('--status')
    s.add_argument('--width', type=int, default=230)
    sub.add_parser('summary')
    c = sub.add_parser('check')
    c.add_argument('specs', nargs='*')
    c.add_argument('--limit', type=int, default=8)
    a = ap.parse_args()
    return {'show': cmd_show, 'summary': cmd_summary, 'check': cmd_check}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
