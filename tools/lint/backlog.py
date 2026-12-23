#!/usr/bin/env python3
"""Counts the ratcheted backlogs, so a plan cites this command instead of a number that
goes stale (a header count read 32, 24 and 30 on one day).

  tools/lint/backlog.py [CHECK ...] [--rev REV]

One line per check: its findings and the files (or components) holding them, from

  tools/lint/ratchet.json              source_lint.py's checks (header-bodies: headers)
  tools/size/exceptions.json           size: files over the line limit, functions over it
  tools/check-release/ratchet.json     check_release.py's README scans, per component
  tools/check-deps/unlabelled-tests.json  ctest tests naming no build target, per preset
                                       (unlabelled-tests: tools/tests/build_target_labels.py)

CHECK names (`header-bodies`, `short-name`, `size`, `names-line`) narrow the list; with
--rev, the files as they are at that git revision. Exit 2 when a file cannot be read or a
CHECK is unknown.
"""
import argparse
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LINT, SIZE, README, LABELS = ('tools/lint/ratchet.json', 'tools/size/exceptions.json',
                              'tools/check-release/ratchet.json',
                              'tools/check-deps/unlabelled-tests.json')


def load(path, rev, root):
    if rev:
        p = subprocess.run(['git', 'show', '%s:%s' % (rev, path)], cwd=root,
                           capture_output=True, text=True)
        if p.returncode != 0:
            raise ValueError(p.stderr.strip() or 'git show failed')
        return json.loads(p.stdout)
    with open(os.path.join(root, path)) as f:
        return json.load(f)


def counts(lint, size, readme, labels=None):
    """[(check, findings, holders, what a holder is)] in a fixed order."""
    out = []
    for check, entries in lint.items():
        if not isinstance(entries, dict):
            continue  # `_doc`
        if check == 'header-bodies':
            out.append((check, len(entries), len(entries), 'headers'))
        else:
            out.append((check, sum(len(v) for v in entries.values()), len(entries), 'files'))
    files, functions = size.get('files', {}), size.get('functions', {})
    out.append(('size', len(files) + len(functions),
                len(set(files) | {k.rsplit(':', 1)[0] for k in functions}),
                'files (%d over the file limit, %d functions)' % (len(files), len(functions))))
    for check, entry in readme.items():
        held = entry.get('held') if isinstance(entry, dict) else None
        if isinstance(held, dict):
            out.append((check, sum(len(v) for v in held.values()), len(held), 'components'))
    if labels is not None:
        presets = {k: v for k, v in labels.items() if isinstance(v, list)}
        out.append(('unlabelled-tests', sum(len(v) for v in presets.values()), len(presets),
                    'presets'))
    return out


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('checks', nargs='*', metavar='CHECK')
    ap.add_argument('--rev', help='count the backlogs at this git revision')
    args = ap.parse_args(argv)
    try:
        rows = counts(*(load(p, args.rev, root) for p in (LINT, SIZE, README, LABELS)))
    except (OSError, ValueError) as e:
        print('backlog: %s' % e)
        return 2
    unknown = [c for c in args.checks if c not in {r[0] for r in rows}]
    if unknown:
        print('backlog: unknown check %s; the checks: %s' % (
            ', '.join(unknown), ', '.join(r[0] for r in rows)))
        return 2
    for check, findings, holders, what in rows:
        if not args.checks or check in args.checks:
            print('%-18s %6d in %d %s' % (check, findings, holders, what))
    return 0


if __name__ == '__main__':
    sys.exit(main())
