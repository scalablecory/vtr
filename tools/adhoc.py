#!/usr/bin/env python3
"""Ad-hoc branches (plan/adhoc/README.md): their state, and closing one.

    tools/adhoc.py list
    tools/adhoc.py close BRANCH --merged COMMIT
    tools/adhoc.py close BRANCH --parked
    tools/adhoc.py close BRANCH --abandoned "REASON"

`list` prints each branch's index status, the status in its plan document (they must
agree), its open work items and whether its worktree still exists.

`close` sets the plan document's Status line and the index row together, adds a log line,
and prints the open items (`- [ ]`), which must go somewhere the roadmap sees them: the
owner's standing direction is that open items go into the next phase. Review 2026-12-09:
a merge done by another session left the index `active`, and two merged branches left 18
open items that no phase held.
"""
import argparse
import datetime
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
ADHOC = os.path.join(ROOT, 'plan', 'adhoc')
INDEX = os.path.join(ADHOC, 'README.md')
ROW = re.compile(r'^\| \[([\w.-]+)\]\(\1\.md\) \| ([\d-]+) \| ([^|]+?) \| (.*) \|$', re.M)
STATUS = re.compile(r'^- Status: (.*)$', re.M)


def open_items(text):
    """The unticked work items, each with its continuation lines."""
    items, cur = [], None
    for line in text.splitlines():
        if line.startswith('- [ ] '):
            cur = [line[6:].strip()]
            items.append(cur)
        elif cur is not None and line.startswith('      ') and line.strip():
            cur.append(line.strip())
        else:
            cur = None
    return [' '.join(i) for i in items]


def cmd_list(_):
    index = open(INDEX).read()
    for name, started, status, _ in ROW.findall(index):
        doc = open(os.path.join(ADHOC, name + '.md')).read()
        m = STATUS.search(doc)
        doc_status = m.group(1).strip() if m else '(no Status line)'
        agree = '' if doc_status.split()[0] == status.split()[0] else \
            '  MISMATCH: the plan document says %r' % doc_status
        wt = os.path.expanduser('~/.worktrees/vtr/' + name)
        print('%-16s %-10s %-22s open items: %2d  worktree: %s%s' % (
            name, started, status, len(open_items(doc)),
            'yes' if os.path.isdir(wt) else 'no', agree))
    return 0


def cmd_close(a):
    doc_path = os.path.join(ADHOC, a.branch + '.md')
    if not os.path.isfile(doc_path):
        sys.exit('adhoc: no plan document plan/adhoc/%s.md' % a.branch)
    if a.merged:
        status = 'merged (%s)' % a.merged
    elif a.parked:
        status = 'parked'
    else:
        status = 'abandoned'
    today = datetime.date.today().isoformat()
    doc = open(doc_path).read()
    if not STATUS.search(doc):
        sys.exit('adhoc: plan/adhoc/%s.md has no "- Status:" line' % a.branch)
    doc = STATUS.sub('- Status: ' + status, doc, count=1)
    note = {'merged (%s)' % a.merged: 'merged as %s' % a.merged, 'parked': 'parked',
            'abandoned': 'abandoned: %s' % a.abandoned}[status]
    doc = doc.rstrip('\n') + '\n- %s: %s (tools/adhoc.py close).\n' % (today, note)
    index = open(INDEX).read()
    rows = [m for m in ROW.finditer(index) if m.group(1) == a.branch]
    if not rows:
        sys.exit('adhoc: no index row for %s in plan/adhoc/README.md' % a.branch)
    m = rows[0]
    index = index[:m.start(3)] + status + index[m.end(3):]
    with open(doc_path, 'w') as f:
        f.write(doc)
    with open(INDEX, 'w') as f:
        f.write(index)
    print('[ok] %s: %s (plan document and index row)' % (a.branch, status))
    items = open_items(doc)
    if items:
        print('%d open item(s) to carry into the roadmap (the next phase), each with its gap:'
              % len(items))
        for i in items:
            print('  - ' + (i if len(i) < 200 else i[:197] + '...'))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('list')
    c = sub.add_parser('close')
    c.add_argument('branch')
    g = c.add_mutually_exclusive_group(required=True)
    g.add_argument('--merged', metavar='COMMIT')
    g.add_argument('--parked', action='store_true')
    g.add_argument('--abandoned', metavar='REASON')
    a = ap.parse_args()
    return {'list': cmd_list, 'close': cmd_close}[a.cmd](a)


if __name__ == '__main__':
    sys.exit(main())
