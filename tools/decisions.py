#!/usr/bin/env python3
"""Decision records (design/decisions/): what each governs, and its numbered items.

    tools/decisions.py check              # every record's Governs line and item citations
    tools/decisions.py governs [--write] [NNNN ...]  # the Governs lines the citations imply,
                                          # of these records or of all
    tools/decisions.py items NNNN         # a record's numbered items, one line each
    tools/decisions.py number NNNN ...    # number a record's unnumbered items
    tools/decisions.py renumber RECORD NEW [--base REV] [--write]   # move it to a number
    tools/decisions.py reserve [COUNT]    # take the next free numbers

Governs (review AW-41, item C14). A record's header carries `- Governs: <paths>`: the
code and build files it rules. The paths come from the citations of the record in the
tree outside `plan/`, `design/` and `research/` ("decision 0022", "decisions 0053 and
0054", "0022 item 14", a link to `decisions/0022-...`). A citing file inside a unit
(the nearest directory below the top level holding a CMakeLists.txt or a README.md: a
component, a tool, an example) counts as that directory; another file counts as
itself, and three or more such files in one directory as the directory; a top-level
index README cites nothing. A
record governing more than 12 paths is written as their top-level directories. A path
written by hand stays when `--write` runs again; a cited path that a written path
already covers (as a prefix) is not added. A record cited nowhere gets `none cited`,
for a person to replace.

`check` fails when a record has no Governs line, names a path that does not exist, or
is cited by a path its line does not cover; and when a citation "NNNN item K" names an
item the record does not have. Output: one line per problem, then a summary line.

Items. The sub-decisions in a record's `## Decision` or `## Decisions` sections are
numbered so code can cite one ("decision 0022 item 14"). A top-level list item reads
`- **14. Label**: ...` or `- **14.** text`, a paragraph `**14. Label.** ...`. Numbers
are never reused or changed; `number` gives each unnumbered top-level list item (and
each paragraph led by a bold label that no list follows) the next free number. The
items of an ordered list (`1. `, as 0009 and 0032 write them) are numbered already and
count as items; fenced code is left alone. `check` reports a number used twice.

Renumbering, for a record whose number main took meanwhile. RECORD is its number, or its
file name when two records have that number (a merge). It moves the file, its heading, every
citation and mention of the file in the tracked files, and writes the index again. When
main has another record of the old number, only citations on lines that the branch added
(those that --base, by default the commit where the branch left main, lacks) are moved: the
others are main's. Bare numbers (`0055's`, `(0055)`) are left and listed, for a person. A
dry run without `--write`.

`reserve` prints the numbers after the highest one that a record has in the checkout or on
any branch of this repository or of its remotes as last fetched, and keeps each as a ref
(refs/decisions/NNNN) that every worktree here sees, so that two sessions never get the same
one. Another machine does not see it: a brief for one there names the number.
"""
import argparse
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import indexes  # noqa: E402
import renumber_decision  # noqa: E402

ROOT = os.environ.get('VTR_DECISIONS_ROOT') or os.path.abspath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))  # the variable: tests
DECISIONS = os.path.join('design', 'decisions')
INDEX = 'design/decisions/README.md'
NUM = r'\d{4}'
SEP = r'(?:\s*,\s*(?:and\s+|or\s+)?|\s+and\s+|\s+or\s+|\s*/\s*)'
REF = r'\[?' + NUM + r'\]?(?:\([^)]*\))?'  # 0022, or [0022](0022-m1b-scope.md)
CITE = re.compile(r'\b[Dd]ecisions?\s+(?P<list>' + REF + r'(?:' + SEP + REF + r')*)'
                  r'|decisions/(?P<path>' + NUM + r')-'
                  r'|\b(?P<item>' + NUM + r'),? items? \d+')
ITEM_CITE = re.compile(r'\b(?:[Dd]ecision\s+)?\[?(' + NUM + r')\]?(?:\([^)]*\))?,? items? (\d+)')
SKIP_DIRS = ('plan/', 'design/', 'research/', '.claude/')
# Their numbers are examples, or name a record's file as data (the path ratchet's entries
# say which record holds a missing path; the record does not govern the list).
SELF = ('tools/decisions.py', 'tools/tests/test_decisions.py', 'tools/renumber_decision.py',
        'tools/tests/test_renumber_decision.py', 'tools/tests/test_indexes.py',
        'tools/tests/test_source_lint.py', 'tools/check-deps/missing-paths.json')
MAX_PATHS = 12
WIDTH = 90
GOVERNS = re.compile(r'^- Governs: (.*(?:\n  .*)*)', re.M)
DECISION_HEAD = re.compile(r'^## Decisions?(?:\s|$)')
BOLD_LEAD = re.compile(r'^\*\*(?!\d+\.)')


def records(root):
    """{number: path relative to root} of every record."""
    d = os.path.join(root, DECISIONS)
    return {f[:4]: os.path.join(DECISIONS, f) for f in sorted(os.listdir(d))
            if re.match(NUM + r'-.*\.md$', f)}


def tracked(root):
    out = subprocess.run(['git', 'ls-files', '-z'], cwd=root, capture_output=True,
                         text=True, check=True).stdout
    return [f for f in out.split('\0') if f]


def read(root, rel):
    try:
        with open(os.path.join(root, rel), encoding='utf-8', errors='replace') as f:
            return f.read()
    except (OSError, IsADirectoryError):
        return None


def cited_numbers(text):
    """Every record number `text` cites."""
    out = set()
    if 'ecision' not in text and ' item' not in text:
        return out  # most files: skip the scan (seconds over the tree)
    for m in CITE.finditer(text):
        if m.group('list'):
            out.update(re.findall(NUM, re.sub(r'\([^)]*\)', '', m.group('list'))))
        else:
            out.add(m.group('path') or m.group('item'))
    return out


def citations(root, files):
    """{record number: set of citing files} outside the skipped trees."""
    out = {}
    for f in files:
        if f.startswith(SKIP_DIRS) or f in SELF or (f.endswith('.md') and '/' not in f):
            continue
        if f.count('/') == 1 and os.path.basename(f) == 'README.md':
            continue  # a top-level index (libraries/README.md) describes, it does not obey
        text = read(root, f)
        if text is None or '\0' in text[:1024]:
            continue
        for n in cited_numbers(text):
            out.setdefault(n, set()).add(f)
    return out


def units(files, cmake_dirs):
    """The paths a set of citing files stands for (see the module comment)."""
    out, loose = set(), {}
    for f in files:
        d = os.path.dirname(f)
        while d and d not in cmake_dirs:
            d = os.path.dirname(d)
        if '/' in d:  # below the top level
            out.add(d + '/')
        else:
            loose.setdefault(os.path.dirname(f), []).append(f)
    for d, fs in loose.items():
        if d and len(fs) >= 3:
            out.add(d + '/')
        else:
            out.update(fs)
    return out


def collapse(paths):
    return {p.split('/', 1)[0] + '/' if '/' in p else p for p in paths}


def covered(path, entries):
    return any(path == e or (e.endswith('/') and path.startswith(e)) for e in entries)


def parse_governs(text):
    m = GOVERNS.search(text)
    if not m:
        return None
    return re.findall(r'`([^`]+)`', m.group(1))


def wanted(existing, cited, root):
    """The Governs entries: the live written ones plus the cited ones they miss."""
    keep = [e for e in existing or [] if os.path.exists(os.path.join(root, e))]
    add = sorted(p for p in cited if not covered(p, keep))
    entries = sorted(set(keep) | set(add))
    if len(entries) > MAX_PATHS:
        entries = sorted(collapse(entries))
    return entries


def governs_line(entries):
    if not entries:
        return '- Governs: none cited'
    words = ['`%s`%s' % (e, ',' if i < len(entries) - 1 else '') for i, e in enumerate(entries)]
    lines, cur = [], '- Governs:'
    for w in words:
        if len(cur) + 1 + len(w) > WIDTH:
            lines.append(cur)
            cur = ' '
        cur += ' ' + w
    lines.append(cur)
    return '\n'.join(lines)


def set_governs(text, line):
    """`text` with its Governs line replaced, or added at the end of the header bullets."""
    if GOVERNS.search(text):
        return GOVERNS.sub(lambda _: line, text, count=1)
    lines = text.split('\n')
    i = 1
    while i < len(lines) and not lines[i].startswith('- '):
        i += 1
    while i < len(lines) and (lines[i].startswith('- ') or lines[i].startswith('  ')):
        i += 1
    lines.insert(i, line)
    return '\n'.join(lines)


def analyse(root):
    """(records, {number: cited paths}, files)."""
    files = tracked(root)
    cmake_dirs = {os.path.dirname(f) for f in files
                  if os.path.basename(f) in ('CMakeLists.txt', 'README.md')}
    cites = citations(root, files)
    recs = records(root)
    return recs, {n: units(cites.get(n, ()), cmake_dirs) for n in recs}, files, cites


def decision_spans(lines):
    """Indices of the lines inside the Decision sections, outside fenced code."""
    inside, fence = False, False
    for i, ln in enumerate(lines):
        if ln.startswith('## '):
            inside = bool(DECISION_HEAD.match(ln))
            continue
        if ln.startswith('```'):
            fence = not fence
            continue
        if inside and not fence:
            yield i


def items(text):
    """[(number, first line)] of a record's numbered items, in order of appearance: the
    bold numbers `number` writes, and the items of an ordered list (0009, 0032)."""
    lines = text.split('\n')
    out = []
    for i in decision_spans(lines):
        m = re.match(r'^(?:- )?\*\*(\d+)\.|^(\d+)\. ', lines[i])
        if m:
            out.append((int(m.group(1) or m.group(2)), lines[i]))
    return out


def number(text):
    """`text` with each unnumbered item numbered; (new text, count numbered)."""
    lines = text.split('\n')
    used = [n for n, _ in items(text)]
    nxt = max(used, default=0) + 1
    span = list(decision_spans(lines))
    inside = set(span)
    done = 0
    for i in span:
        ln = lines[i]
        para_start = i == 0 or not lines[i - 1].strip() or lines[i - 1].startswith('#')
        if ln.startswith('- '):
            if re.match(r'^- \*\*\d+\.', ln):
                continue
            if ln.startswith('- **'):
                lines[i] = '- **%d. %s' % (nxt, ln[4:])
            else:
                lines[i] = '- **%d.** %s' % (nxt, ln[2:])
        elif para_start and BOLD_LEAD.match(ln):
            # A bold-led paragraph that a list follows is a group heading: its items
            # are numbered, not it.
            j = i + 1
            while j in inside and lines[j].strip() and not lines[j].startswith('- '):
                j += 1
            while j in inside and not lines[j].strip():
                j += 1
            if j in inside and lines[j].startswith('- '):
                continue
            lines[i] = '**%d. %s' % (nxt, ln[2:])
        else:
            continue
        nxt += 1
        done += 1
    return '\n'.join(lines), done


def cmd_governs(a):
    recs, cited, _, _ = analyse(ROOT)
    if a.records and not set(a.records) <= set(recs):
        print('governs: no record %s' % ', '.join(sorted(set(a.records) - set(recs))))
        return 1
    if a.records:
        recs = {n: rel for n, rel in recs.items() if n in a.records}
    changed = []
    for n, rel in recs.items():
        text = read(ROOT, rel)
        line = governs_line(wanted(parse_governs(text), cited[n], ROOT))
        new = set_governs(text, line)
        if new != text:
            changed.append(n)
            if a.write:
                with open(os.path.join(ROOT, rel), 'w', encoding='utf-8') as f:
                    f.write(new)
            elif a.verbose:
                print('%s: %s' % (n, line.replace('\n', '')))
    verb = 'rewritten' if a.write else 'would change'
    print('governs: %d records, %d %s%s' % (len(recs), len(changed), verb,
                                           (': ' + ' '.join(changed)) if changed else ''))
    return 0


def cmd_check(a):
    recs, cited, files, cites = analyse(ROOT)
    problems = []
    texts = {n: read(ROOT, rel) for n, rel in recs.items()}
    for n in recs:
        g = parse_governs(texts[n])
        if g is None:
            problems.append('%s: no Governs line' % n)
            continue
        for e in g:
            if not os.path.exists(os.path.join(ROOT, e)):
                problems.append('%s: Governs names %s, which does not exist' % (n, e))
        for p in sorted(cited[n]):
            if not covered(p, g):
                problems.append('%s: cited in %s, not in its Governs line' % (n, p))
    have = {n: {k for k, _ in items(t)} for n, t in texts.items()}
    for n, t in texts.items():
        seen = [k for k, _ in items(t)]
        for k in sorted({k for k in seen if seen.count(k) > 1}):
            problems.append('%s: item %d is numbered twice' % (n, k))
    for f in files:
        if f in SELF or f.endswith(('.png', '.pdf')):
            continue
        text = read(ROOT, f)
        if text is None or ' item' not in text or '\0' in text[:1024]:
            continue
        for m in ITEM_CITE.finditer(text):
            n, k = m.group(1), int(m.group(2))
            if n in recs and k not in have[n]:
                problems.append('%s: cites %s item %d, which the record does not number'
                                % (f, n, k))
    for p in problems[:a.limit]:
        print(p)
    if len(problems) > a.limit:
        print('(%d more; --limit N)' % (len(problems) - a.limit))
    print('decisions check: %d records, %s' % (len(recs), '%d problem(s)' % len(problems)
                                               if problems else 'ok'))
    return 1 if problems else 0


def cmd_items(a):
    recs = records(ROOT)
    if a.record not in recs:
        print('no record %s' % a.record)
        return 1
    found = items(read(ROOT, recs[a.record]))
    for k, ln in found:
        title = re.sub(r'^(?:- )?\*\*\d+\.\s*|^\d+\.\s*', '', ln).replace('**', '')
        print('%3d %s' % (k, title[:80]))
    if not found:
        print('%s has no numbered items' % a.record)
    return 0


def cmd_number(a):
    recs = records(ROOT)
    for r in a.records:
        if r not in recs:
            print('no record %s' % r)
            return 1
        text = read(ROOT, recs[r])
        new, done = number(text)
        if new != text:
            with open(os.path.join(ROOT, recs[r]), 'w', encoding='utf-8') as f:
                f.write(new)
        print('%s: %d item(s) numbered, %d in all' % (r, done, len(items(new))))
    return 0


def cmd_renumber(a):
    try:
        # SELF's numbers are examples; the index is written again below.
        files = [f for f in tracked(ROOT) if f not in SELF and f != INDEX]
        path, new_path, texts, left, note = renumber_decision.plan(
            ROOT, a.record, a.new, files, CITE, a.base)
        if a.write:
            renumber_decision.apply(ROOT, path, new_path, texts)
    except ValueError as e:
        print('decisions renumber: %s' % e)
        return 1
    if a.write:
        with open(os.path.join(ROOT, INDEX), encoding='utf-8') as f:
            index = f.read()
        with open(os.path.join(ROOT, INDEX), 'w', encoding='utf-8') as f:
            f.write(indexes.splice(index, indexes.decisions_index(ROOT), INDEX))
    for f, (_, count) in sorted(texts.items()):
        print('%s: %d' % (f, count))
    for f, n, line in left[:a.limit]:
        print('left: %s:%d: %s' % (f, n, line[:120]))
    if len(left) > a.limit:
        print('(%d more; --limit N)' % (len(left) - a.limit))
    print('decisions renumber: %s -> %s, %d citation(s) in %d file(s) (%s), %d bare number(s) '
          'left%s' % (os.path.basename(path), os.path.basename(new_path),
                      sum(n for _, n in texts.values()), len(texts), note, len(left),
                      '' if a.write else '; nothing written: --write'))
    return 0


def cmd_reserve(a):
    try:
        print(' '.join(renumber_decision.reserve(ROOT, a.count)))
    except ValueError as e:
        print('decisions reserve: %s' % e)
        return 1
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('check')
    c.add_argument('--limit', type=int, default=20)
    g = sub.add_parser('governs')
    g.add_argument('records', nargs='*', metavar='NNNN', help='only these (default: every one)')
    g.add_argument('--write', action='store_true', help='rewrite the records')
    g.add_argument('-v', '--verbose', action='store_true', help='print each changed line')
    i = sub.add_parser('items')
    i.add_argument('record')
    n = sub.add_parser('number')
    n.add_argument('records', nargs='+')
    r = sub.add_parser('renumber')
    r.add_argument('record', help='its number, or its file name')
    r.add_argument('new', help='the number it gets')
    r.add_argument('--base', metavar='REV', help='the commit whose lines are not the record\'s')
    r.add_argument('--write', action='store_true', help='move it (a dry run without)')
    r.add_argument('--limit', type=int, default=20)
    v = sub.add_parser('reserve')
    v.add_argument('count', nargs='?', type=int, default=1)
    a = ap.parse_args()
    return {'check': cmd_check, 'governs': cmd_governs, 'items': cmd_items,
            'number': cmd_number, 'renumber': cmd_renumber, 'reserve': cmd_reserve}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
