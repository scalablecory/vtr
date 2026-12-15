#!/usr/bin/env python3
"""Saves a review's uncommitted repro edits as a `.patch` beside its report, then puts the
files back as they were committed.

    tools/review_patch.py REPORT.md PATH... [--keep] [--force]

An adversarial review makes its repro test cases with Edit and Write, then keeps them as
a patch beside the report (`.claude/skills/adversarial-review/SKILL.md`). This does the
shell part that Edit and Write cannot: the changes under each PATH (a file or a
directory; tracked files changed since HEAD, and untracked files, which come in as new
files) go into REPORT's name with `.patch` for `.md` (plan/reviews/2026-12-15-x.md:
plan/reviews/2026-12-15-x.patch). It checks that the patch applies in reverse to the
tree as it is (so it holds exactly the edits), then restores the tracked files with
`git checkout` and deletes the untracked ones it took. The report and the patch are
never part of it.

--keep writes the patch and leaves the files as they are. A patch file that exists is
refused unless --force. Exit 1 when no PATH holds a change, or on a refusal.
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))


def git(args, root, check=True):
    return subprocess.run(['git'] + args, cwd=root, capture_output=True, text=True,
                          check=check)


def patch_path(report):
    """REPORT's `.patch`: `.md` replaced, or `.patch` added."""
    base, ext = os.path.splitext(report)
    return (base if ext == '.md' else report) + '.patch'


def changes(paths, root, leave_out):
    """(tracked files changed since HEAD, untracked files) under `paths` (relative to
    `root`), sorted, without those in `leave_out`."""
    tracked = git(['diff', '--name-only', 'HEAD', '--'] + paths, root).stdout.split()
    new = git(['ls-files', '--others', '--exclude-standard', '--'] + paths,
              root).stdout.split()
    return ([p for p in sorted(tracked) if p not in leave_out],
            [p for p in sorted(new) if p not in leave_out])


def diff_text(tracked, new, root):
    """One patch: the tracked files' diff against HEAD and each untracked file as new."""
    text = git(['diff', '--binary', 'HEAD', '--'] + tracked, root).stdout if tracked else ''
    for p in new:
        # --no-index exits 1 when the files differ, which they always do here.
        text += git(['diff', '--binary', '--no-index', '--', '/dev/null', p], root,
                    check=False).stdout
    return text


def main(argv=None, root=ROOT):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog=__doc__.split('\n\n', 1)[1])
    ap.add_argument('report', help='the review report the patch goes beside')
    ap.add_argument('paths', nargs='+', metavar='PATH',
                    help='files or directories whose uncommitted changes are the repro')
    ap.add_argument('--keep', action='store_true', help='leave the edits in place')
    ap.add_argument('--force', action='store_true', help='replace an existing patch')
    a = ap.parse_args(argv)
    rel = lambda p: os.path.relpath(os.path.abspath(p), root)  # noqa: E731
    report = rel(a.report)
    out = patch_path(report)
    if os.path.exists(os.path.join(root, out)) and not a.force:
        print('review_patch: refused: %s exists (--force replaces it)' % out)
        return 1
    tracked, new = changes([rel(p) for p in a.paths], root, {report, out})
    if not tracked and not new:
        print('review_patch: no uncommitted change under %s' % ', '.join(a.paths))
        return 1
    text = diff_text(tracked, new, root)
    full = os.path.join(root, out)
    os.makedirs(os.path.dirname(full) or '.', exist_ok=True)
    with open(full, 'w', encoding='utf-8') as f:
        f.write(text)
    check = git(['apply', '--reverse', '--check', out], root, check=False)
    if check.returncode != 0:
        os.remove(full)
        print('review_patch: the patch does not apply in reverse to the tree; not written, '
              'nothing restored: %s' % check.stderr.strip()[:300])
        return 1
    print('review_patch: wrote %s: %d changed file(s), %d new' % (out, len(tracked), len(new)))
    for p in tracked + new:
        print('  ' + p)
    if a.keep:
        return 0
    if tracked:
        git(['checkout', 'HEAD', '--'] + tracked, root)
    for p in new:
        os.remove(os.path.join(root, p))
    print('review_patch: restored %d file(s), removed %d new one(s); `git apply %s` brings '
          'them back' % (len(tracked), len(new), out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
