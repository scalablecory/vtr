#!/usr/bin/env python3
"""Query and check the compliance matrices in research/protocols/compliance/.

  compliance.py show SPEC [PATTERN] [--status WORD]   rows of one matrix, one line each
  compliance.py summary                               status counts per matrix
  compliance.py check [SPEC ...] [--limit N]          do the rows' claims hold up?
  compliance.py cases                                 does every cited test case exist?
  compliance.py uncited SPEC                          an RFC's requirements without a row

SPEC is a file stem or its number (`rfc9293`, `9293`, `virtio`). PATTERN is a
case-insensitive regex matched against the whole row (`show 9293 'zero|probe'`,
`show 1122 '^3\\.2\\.2'` for a section). Use `show` instead of printing a matrix.

`check` reports, per row (plan/rules.md, "What implemented means"):
  no-test       the status claims the requirement (met, implemented) and no test is cited
  missing-test  a quoted test-case name that is no TEST_CASE in the tree
  missing-name  a backticked test, target or symbol that names nothing in the tree
  bad-status    a status outside the vocabulary
It cannot tell whether a cited test exercises the requirement; that is the reviewer's job.

`cases` is check's missing-test alone, over the matrices and the behaviour surveys
(surveys/*.md, whose test column is "Our test"): a text scan taking about a second, run by
`ci.sh deps` so a renamed test case fails before a merge rather than in `ci.sh compliance`
after it. The exit status is 1 if anything is reported.

`uncited SPEC` lists the sections of an RFC with a sentence that has a MUST, a SHOULD or a MAY,
and which no row of its matrix names (rfc.py reads the text). A list to read and no check: an
introduction or an appendix often needs no row.
"""
import argparse
import glob
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rfc  # noqa: E402  the text of an RFC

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


def read(path):
    with open(path, errors='replace') as f:
        return f.read()


def rows(path):
    """Yields (line number, {column: cell}) for each table row; columns from the header."""
    cols = None
    for n, line in enumerate(read(path).splitlines(), 1):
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


def surveys():
    """The behaviour surveys (surveys/*.md): rows of other projects' tests, each with the
    test of ours that covers it."""
    return sorted(glob.glob(os.path.join(DIR, 'surveys', '*.md')))


def evidence(row):
    """(test cell text, code cell text) across the column layouts in use (a survey's test
    column is "Our test")."""
    test = row.get('test', row.get('test or code', row.get('our test', '')))
    return test, row.get('code', '')


def cited_cases(row):
    """The test-case names a row cites: the quoted strings of its test column."""
    return re.findall(r'"([^"]+)"', evidence(row)[0])


def cited(cite, lowered):
    """Whether a cited name is a TEST_CASE name, or a part of one (a row may quote the
    distinctive part), case ignored; `lowered` holds the names in lower case."""
    return any(cite.lower() in c for c in lowered)


def test_cases(root=ROOT):
    """Every TEST_CASE name in the tracked C++ sources, and every check name of a
    component's test script (`check('name', ...)` in a tests/*.py outside tools/, such as
    tls's interop_test.py, whose names a survey cites with their `%s` left in)."""
    def tracked(*patterns):
        return subprocess.run(['git', 'ls-files', *patterns], cwd=root, capture_output=True,
                              text=True, check=True).stdout.split()
    cases = []
    for f in tracked('*.cpp', '*.hpp'):
        text = read(os.path.join(root, f))
        if 'TEST_CASE' in text:
            cases += case_names(text)
    for f in tracked('*tests/*.py'):
        if not f.startswith('tools/'):
            cases += check_names(read(os.path.join(root, f)))
    return cases


def check_names(text):
    """The first argument of each `check('...', ...)` call of a test script whose name is
    one string literal, its escapes undone."""
    return [re.sub(r'\\(.)', r'\1', m.group(2)) for m in
            re.finditer(r'\bcheck\(\s*([\'"])((?:(?!\1)[^\\\n]|\\.)*)\1', text)]


def case_names(text):
    """The TEST_CASE names in one source's text. clang-format moves a long name to the next
    line or splits it into adjacent literals; they are joined as the compiler joins them."""
    return [''.join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))) for m in
            re.finditer(r'TEST_CASE\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\)', text)]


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
        text = read(os.path.join(ROOT, f))
        cases += case_names(text)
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
            quoted = cited_cases(row)
            for q in quoted:
                if not cited(q, lowered):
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


def missing_cases(paths, cases):
    """(path, line, cited name) for each quoted test-case name of the files' rows that
    names no TEST_CASE in `cases`."""
    lowered = [c.lower() for c in cases]
    return [(path, n, q) for path in paths for n, row in rows(path)
            for q in cited_cases(row) if not cited(q, lowered)]


def cmd_cases(_):
    """`check`'s missing-test alone, over every matrix and survey: a text scan of the
    sources for `ci.sh deps` (a renamed test once broke three rows that only `ci.sh
    compliance` saw, after the merge)."""
    paths = matrices() + surveys()
    bad = missing_cases(paths, test_cases())
    for path, n, q in bad:
        print('%s:%d: "%s" is no TEST_CASE' % (os.path.relpath(path, ROOT), n, q[:100]))
    print('compliance cases: %d file(s), %s' % (
        len(paths), '%d cited test case(s) missing' % len(bad) if bad else 'ok'))
    return 1 if bad else 0


OTHER_RFC = re.compile(r'\bRFC (\d+)\b[^;]*')
RANGE = re.compile(r'([0-9A-Z]+(?:\.\d+)*)\.(\d+)\s*(?:-|–|to)\s*\1\.(\d+)\b')
ID = re.compile(r'\b[A-Z]+-\d+\b')
PLACE = re.compile(r'(?<![\w.-])(?:\d+|[A-Z])(?:\.\d+)*(?![\w-]|\.\d)')


def cited_places(path, number):
    """The sections, and the requirement ids as RFC 9293 has them (`MUST-16`), that the rows of
    RFC `number`'s matrix name; those of another RFC, which a row may name, left out."""
    out = set()
    for _, row in rows(path):
        cell = row.get('section', row.get('reqid', ''))
        cell = OTHER_RFC.sub(lambda m: m.group(0) if int(m.group(1)) == number else '', cell)
        for base, first, last in RANGE.findall(cell):
            out.update('%s.%d' % (base, n) for n in range(int(first), int(last) + 1))
        out.update(PLACE.findall(cell) + ID.findall(cell))
    return out


def cmd_uncited(a):
    for path in matrices([a.spec]):
        name = os.path.basename(path)[:-3]
        if not re.fullmatch(r'rfc\d+', name):
            print('%s: no RFC, so its text is not looked up' % name)
            continue
        number = int(name[3:])
        cited_here = cited_places(path, number)
        if not cited_here:
            print('%s: left out, for no row of it names a section' % name)
            continue
        try:
            found = rfc.requirements(number, rfc.text_of(number))
        except rfc.NoText as e:
            print('[FAIL] %s' % e)
            return 2
        left = []
        for section, title, sentences in found:
            # A sentence that has an id is cited by that.
            open_ones = [s for s in sentences if not cited_here & set(ID.findall(s))]
            if open_ones and section not in cited_here:
                left.append((section, title, open_ones))
        for section, title, sentences in left:
            print('%s: %d, the first: %s' % (rfc.name_of(section, title), len(sentences),
                                             sentences[0][:a.width]))
        print('compliance uncited: %s: %d of the %d sections with a requirement are in no row '
              '(introductions and appendices often need none: read them)' % (
                  name, len(left), len(found)))
    return 0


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
    sub.add_parser('cases')
    u = sub.add_parser('uncited')
    u.add_argument('spec')
    u.add_argument('--width', type=int, default=160)
    a = ap.parse_args()
    return {'show': cmd_show, 'summary': cmd_summary, 'check': cmd_check,
            'cases': cmd_cases, 'uncited': cmd_uncited}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
