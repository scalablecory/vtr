#!/usr/bin/env python3
"""What changed in tools/lint/ratchet.json between two versions, counting repeats.

  tools/lint/ratchet_diff.py [--base REV] [--head REV]     default: main to the working tree
  tools/lint/ratchet_diff.py --files OLD.json NEW.json

A file's items are a multiset (`name `l` in `f`` listed twice is two findings), so an item
dropped once of two shows as `-1`, where a set difference shows nothing; a header-bodies
count that changed shows as `old -> new`. One line per change, `+` added, `-` dropped:

  + short-name hal/x/x.hpp: name `l` in `init` (x2)
  - history libraries/y/y.cpp: comment: phase 8
  ~ header-bodies hal/x/x.hpp: 678 -> 317

then `ratchet: +A -D items, C counts changed, in F files`. Exit 0 whatever changed; 2 when
a version cannot be read.
"""
import argparse
import collections
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PATH = 'tools/lint/ratchet.json'


def changes(old, new):
    """[(sign, check, file, item or (old count, new count), times)] from ratchet `old` to
    `new`, sorted by check, file and item: sign '+', '-' or '~' (a count changed)."""
    out = []
    for check in sorted(set(old) | set(new)):
        a, b = old.get(check, {}), new.get(check, {})
        if not isinstance(a, dict) or not isinstance(b, dict):
            continue  # `_doc`
        for path in sorted(set(a) | set(b)):
            x, y = a.get(path), b.get(path)
            if isinstance(x, int) or isinstance(y, int):
                if x != y:
                    out.append(('~', check, path, (x, y), 1))
                continue
            before = collections.Counter(x or ())
            after = collections.Counter(y or ())
            for item in sorted(set(before) | set(after)):
                delta = after[item] - before[item]
                if delta:
                    out.append(('+' if delta > 0 else '-', check, path, item, abs(delta)))
    return out


def show(rows, out=print):
    for sign, check, path, item, times in rows:
        if sign == '~':
            what = '%s -> %s' % tuple('none' if v is None else v for v in item)
        else:
            what = item + (' (x%d)' % times if times > 1 else '')
        out('%s %s %s: %s' % (sign, check, path, what))
    added = sum(t for s, _, _, _, t in rows if s == '+')
    dropped = sum(t for s, _, _, _, t in rows if s == '-')
    counts = sum(1 for s, _, _, _, _ in rows if s == '~')
    out('ratchet: +%d -%d items, %d counts changed, in %d files' % (
        added, dropped, counts, len({r[2] for r in rows})))


def at(rev, root=ROOT):
    """The ratchet at git revision `rev` ('' for the working tree)."""
    if not rev:
        with open(os.path.join(root, PATH)) as f:
            return json.load(f)
    p = subprocess.run(['git', 'show', '%s:%s' % (rev, PATH)], cwd=root, capture_output=True,
                       text=True)
    if p.returncode != 0:
        raise ValueError(p.stderr.strip() or 'git show failed')
    return json.loads(p.stdout)


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--base', default='main', help='the old version (default main)')
    ap.add_argument('--head', default='', help='the new version (default: the working tree)')
    ap.add_argument('--files', nargs=2, metavar=('OLD', 'NEW'), help='two ratchet files')
    args = ap.parse_args(argv)
    try:
        if args.files:
            old, new = (json.loads(Path(f).read_text()) for f in args.files)
        else:
            old, new = at(args.base, root), at(args.head, root)
    except (OSError, ValueError) as e:
        print('ratchet_diff: %s' % e)
        return 2
    show(changes(old, new))
    return 0


if __name__ == '__main__':
    sys.exit(main())
