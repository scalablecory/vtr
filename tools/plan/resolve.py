"""`plan.py resolve`: settles a merge conflict in PLAN.md's generated "What's left" section
the one way `.claude/rules/plan.md` allows: take either side, regenerate, stage. A merge
that conflicted there took three commands, and a commit refused by the conflict-marker
hook when `git add` was left out (12g host review fixes self-review). It refuses when a
conflict lies anywhere else in PLAN.md, or when a phase file is still unmerged (the
section is computed from them)."""
import os
import re
import subprocess

from . import report

CONFLICT = re.compile(r'^(<{7}|\|{7}|={7}|>{7})(?: .*)?$')


def hunks(lines):
    """[(first line, last line)] (0-based, inclusive) of each conflict hunk in `lines`;
    ValueError on a hunk that does not close."""
    out, start = [], None
    for i, line in enumerate(lines):
        m = CONFLICT.match(line)
        if not m:
            continue
        if m.group(1)[0] == '<' and start is None:
            start = i
        elif m.group(1)[0] == '>' and start is not None:
            out.append((start, i))
            start = None
    if start is not None:
        raise ValueError('PLAN.md: the conflict at line %d does not close' % (start + 1))
    return out


def first_side(lines, spans):
    """`lines` with each hunk replaced by its first side (a diff3 base dropped)."""
    out, k = [], 0
    for a, b in spans:
        out += lines[k:a]
        side = []
        for line in lines[a + 1:b]:
            if CONFLICT.match(line):
                break
            side.append(line)
        out += side
        k = b + 1
    return out + lines[k:]


def unmerged(root):
    """The paths git lists as unmerged."""
    p = subprocess.run(['git', 'diff', '--name-only', '--diff-filter=U'], cwd=root,
                       capture_output=True, text=True)
    return p.stdout.split() if p.returncode == 0 else []


def resolve(root):
    """(exit code, lines to print)."""
    path = os.path.join(root, 'PLAN.md')
    text = report.P.read(root, 'PLAN.md')
    lines = text.split('\n')
    spans = hunks(lines)
    if not spans:
        if 'PLAN.md' not in unmerged(root):
            return 0, ['plan: resolve: PLAN.md holds no conflict']
        # Still unmerged with no markers left: a `plan.py write` (or a hand edit) ran
        # first. Regenerate and stage it, as a conflict would be (12g (f) self-review).
        return stage(root, path, text, 'no markers left in unmerged PLAN.md; '
                     'regenerated and staged')
    begin = [i for i, line in enumerate(lines) if report.generated_block.begin(report.TOOL)
             .match(line)]
    end = [i for i, line in enumerate(lines) if line == report.generated_block.END]
    if len(begin) != 1 or len(end) != 1 or end[0] < begin[0]:
        return 1, ['plan: resolve: refused: PLAN.md\'s generated section is not one block '
                   'outside the conflicts (resolve it by hand)']
    outside = ['%d-%d' % (a + 1, b + 1) for a, b in spans if a < begin[0] or b > end[0]]
    if outside:
        return 1, ['plan: resolve: refused: PLAN.md conflicts outside its What\'s left '
                   'section, at lines %s (resolve those by hand, then run it again)'
                   % ', '.join(outside)]
    return stage(root, path, '\n'.join(first_side(lines, spans)),
                 '%d conflict(s) in What\'s left settled; PLAN.md regenerated and staged'
                 % len(spans))


def stage(root, path, taken, done):
    """Regenerates the section in `taken`, writes PLAN.md and stages it; refused while a
    plan file is still unmerged."""
    others = [p for p in unmerged(root) if p != 'PLAN.md' and p.startswith('plan/')]
    if others:
        return 1, ['plan: resolve: refused: plan files still unmerged, which the section '
                   'is computed from: %s' % ', '.join(others)]
    new = report.splice(taken, report.section(root))
    with open(path, 'w', encoding='utf-8') as f:
        f.write(new)
    add = subprocess.run(['git', 'add', 'PLAN.md'], cwd=root, capture_output=True, text=True)
    if add.returncode != 0:
        return 1, ['plan: resolve: wrote PLAN.md, but git add failed: %s'
                   % add.stderr.strip()]
    return 0, ['plan: resolve: %s' % done]
