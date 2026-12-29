"""What tools/plan.py prints and writes: the `left` listing, PLAN.md's generated "What's
left" section, and the checks."""
import os
import sys

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), '..')))
import generated_block  # noqa: E402

from . import items as P  # noqa: E402
from . import shape  # noqa: E402

TOOL = 'tools/plan.py'
SHOWN = 3            # open items per phase in the generated section
SECTION_WIDTH = 80   # characters of an item's text there

# Phase files with no open item that stay in plan/ until the owner approves their close
# (plan/rules.md, "Closing a phase"): file -> why. `check` notes each, and fails on an
# entry whose file is gone or has an open item again, so the list only shrinks.
WAITING = {}


def phases(root, wanted=(), milestone=None):
    """[(phase id, file, [Item], status cell)] of the open phase files in the status
    table's order, only those wanted (ids) and in milestone when given."""
    status = {path: cell for _, path, cell in P.status_rows(root)}
    by_file = {rel: pid for pid, rel in P.phase_files(root)}
    wanted = [by_file.get(w[w.find('plan/'):] if 'plan/' in w else 'plan/' + w, w)
              if w.endswith('.md') else w for w in wanted]
    keep = set(wanted)
    if milestone:
        ms = P.milestones(root)
        if milestone not in ms:
            raise ValueError('no milestone %s in PLAN.md; the milestones are %s'
                             % (milestone, ', '.join(ms)))
        keep = (keep & set(ms[milestone])) if keep else set(ms[milestone])
    out = []
    for pid, rel in P.phase_files(root):
        if keep and pid not in keep:
            continue
        out.append((pid, rel, P.parse(P.read(root, rel)), status.get(rel, '')))
    unknown = set(wanted) - {pid for pid, _ in P.phase_files(root)}
    if unknown:
        raise ValueError('no open phase %s; open phases are in plan/phase-*.md (done ones in '
                         'plan/done/)' % ', '.join(sorted(unknown)))
    return out


def count_text(c):
    open_top, open_sub, ticked = c
    return '%d open, %d open sub-items, %d ticked' % (open_top, open_sub, ticked)


def drift(status, c):
    """A note when the status row says a phase has not started but items are ticked."""
    if status.startswith('Not started') and c[2]:
        return 'the status row says "Not started"'
    return ''


def item_line(it, pad, text=None, marks=('- [x] ', '- [ ] '), ids=False):
    below = it.open_below()
    tail = ' (%d open sub-item%s)' % (below, '' if below == 1 else 's') if below else ''
    if ids and it.ids:
        tail += ' [%s]' % ', '.join(it.ids)
    return '%s%s%s%s' % (pad, marks[0] if it.ticked else marks[1], text or it.text, tail)


def left(root, wanted=(), milestone=None, depth=1, ids=False):
    """The lines of `tools/plan.py left`."""
    out, total = [], [0, 0, 0]
    rows = phases(root, wanted, milestone)
    for pid, rel, its, status in rows:
        c = P.counts(its)
        total = [a + b for a, b in zip(total, c)]
        note = drift(status, c)
        out.append('%s  %s: %s%s' % (pid, rel, count_text(c), '; ' + note if note else ''))

        def show(level, d):
            for it in level:
                if it.has_open():
                    out.append(item_line(it, '    ' * d, ids=ids))
                    if d < depth:
                        show(it.children, d + 1)
        show(its, 1)
    out.append('plan: %d phases: %s' % (len(rows), count_text(total)))
    return out


def section(root):
    """The body of PLAN.md's generated "What's left" section: a line for each phase, and the
    first open items of those in the milestone in work, the first one with work left."""
    rows = phases(root)
    has_work = {pid for pid, _, its, _ in rows if any(it.has_open() for it in its)}
    name, now = next(((m, set(pids)) for m, pids in P.milestones(root).items()
                      if has_work & set(pids)), ('', set()))
    total = [0, 0, 0]
    body = []
    for pid, _, its, status in rows:
        c = P.counts(its)
        total = [a + b for a, b in zip(total, c)]
        note = drift(status, c)
        body.append('- %s: %d open, %d sub-items%s' % (pid, c[0], c[1],
                                                      '; ' + note if note else ''))
        shown = [it for it in its if it.has_open()] if pid in now else []
        for it in shown[:SHOWN]:
            body.append(item_line(it, '  ', P.one_line(it.text, SECTION_WIDTH),
                                  ('- (ticked) ', '- ')))
        if len(shown) > SHOWN:
            body.append('  - and %d more' % (len(shown) - SHOWN))
    head = '%d phase files open: %s.' % (len(rows), count_text(total))
    if name:
        head += ' The first items are those of %s;' % name
    return '\n'.join([head + ' `tools/plan.py left [PHASE...] [--depth 2]` lists them all.',
                      ''] + body)


def splice(text, body):
    return generated_block.splice(text, body, 'PLAN.md', TOOL, 'design/decisions/README.md')


def check(root):
    """(problems, notes): problems fail `check`."""
    problems, notes = [], []
    open_files = {rel for _, rel in P.phase_files(root)}
    for pid, rel, its, status in phases(root):
        c = P.counts(its)
        if c[0] + c[1] == 0:
            if rel in WAITING:
                notes.append('%s has no open item and stays: %s' % (rel, WAITING[rel]))
            else:
                problems.append('%s has no open item: move it to plan/done/ (`git mv`), and '
                                'its status-table link with it (plan/rules.md, "Closing a '
                                'phase")' % rel)
        elif rel in WAITING:
            problems.append('%s has open items again: drop its entry from WAITING in '
                            'tools/plan/report.py' % rel)
        note = drift(status, c)
        if note:
            notes.append('%s: %s, with %d ticked' % (pid, note, c[2]))
    for rel in sorted(set(WAITING) - open_files):
        problems.append('%s is gone from plan/: drop its entry from WAITING in '
                        'tools/plan/report.py' % rel)
    try:
        text = P.read(root, 'PLAN.md')
        if splice(text, section(root)) != text:
            problems.append('PLAN.md\'s "What\'s left" section is stale: run `tools/plan.py '
                            'write` and commit it with the ticks')
    except ValueError as e:
        problems.append(str(e))
    return problems + shape.check(root), notes
