"""What `--since REV` selects of a spec, by the reasons of reasons.py, and what `--near-hunks N` and
`--only never-ran` keep of it, with a reason for each entry that they leave out.

These two are for the end of a batch, when `--since` alone selects more than the tier holds: a
change of a CMake file that every test is built with selected 14,091 old entries, over 14 hours,
and that of a shared header hundreds. `--near-hunks N` keeps the old entries whose own code has a
changed line within N lines, and those whose filter names a case that changed. `--only never-ran`
keeps the entries that the branch added and that no run here has seen pass (unproven.py). Given
together they select what either does.

An old entry without a run on this machine is not `never-ran`: the record of the runs is as old
as the machine. The last line counts those that `--near-hunks` leaves out, and `--unproven` names
them."""
import collections
import functools
import os
import re
import subprocess

from . import oracle
from . import reasons
from . import since
from . import spec as specs
from . import unproven

NEVER = 'never-ran'
HUNK = re.compile(r'@@ -\d+(?:,(\d+))? \+(\d+)(?:,(\d+))? @@')


class Since:
    """--since's selection over the specs of a run: `run`, the reasons that select an entry;
    `why` {id(entry): its main reason}, `all` {id(entry): all its reasons} and `left`, the
    entries left out per reason."""

    def __init__(self, change, run):
        self.change, self.run = change, set(run)
        self.why, self.all, self.left = {}, {}, collections.Counter()

    def told(self, m):
        """Why the entry `m` was selected, each reason with the changed file that gives it."""
        return reasons.told(self.all[id(m)], self.change.places.get(id(m)))

    def select(self, spec, muts, rev, root):
        """(the entries to run, their number per reason, those left out per reason)."""
        fresh = specs.entries_since(spec, muts, rev, root)
        keep, taken, left = [], collections.Counter(), collections.Counter()
        for m in muts:
            why = {'entry'} if m in fresh else self.change.reasons(m)
            if why & self.run:
                self.why[id(m)], self.all[id(m)] = reasons.main_reason(why & self.run), why
                taken[self.why[id(m)]] += 1
                keep.append(m)
            elif why:
                left[reasons.main_reason(why)] += 1
        self.left += left
        return keep, taken, left


def counted(numbers):
    """` (5 entry, 4 file scope)`, in the reasons' order."""
    out = ', '.join('%d %s' % (numbers[r], r) for r in reasons.RUN + reasons.LEFT_OUT
                    if numbers[r])
    return ' (%s)' % out if out else ''


def left_out(left, asked=None):
    """What --since left out, and why; `asked`: --reason, which chose instead of the rules."""
    return '%d left out%s%s' % (sum(left.values()), counted(left),
                                '; --reason asks for others' if asked else
                                '; --all-inputs runs those elsewhere' if left['elsewhere']
                                else '')


def reasons_asked(ap, a):
    """The reasons that select an old entry: --reason's, or the rules' own."""
    if a.reason is None:
        return reasons.RUN + (('elsewhere',) if a.all_inputs else ())
    asked = tuple(r.strip() for r in a.reason.split(',') if r.strip())
    known = reasons.RUN + reasons.LEFT_OUT
    wrong = [r for r in asked if r not in known]
    if wrong or not asked:
        ap.error('--reason: %r is none of: %s' % (', '.join(wrong), ', '.join(known)))
    return asked


def differing(commit, path, root):
    """[(first line, last line)] of the working tree's `path` that differ from the `commit`. Lines
    that only went are the two that they stood between. None when git cannot say, as of a file that
    it does not track."""
    return every_differing(commit, root, path).get(path)


def every_differing(commit, root, *paths):
    """{path: differing()} of each file, or of these `paths`, that has such lines: one question to
    git, where a closing selection asked for each of 1600 files."""
    p = subprocess.run(['git', '-c', 'core.quotePath=false', 'diff', '-U0', '--no-renames',
                        '--no-ext-diff', '--no-color', '--src-prefix=a/', '--dst-prefix=b/', commit,
                        '--', *paths], cwd=root, capture_output=True)
    out, was, path, skip = {}, None, None, 0
    # A carriage return inside a line ends it for Python's text mode, and not for git.
    for line in p.stdout.decode(errors='replace').split('\n') if p.returncode == 0 else ():
        if skip:  # a changed line may look like any other line of a diff
            skip -= line[:1] in ('-', '+')
            continue
        m = HUNK.match(line)
        if m:
            first, count = int(m[2]), int(m[3] or 1)
            out.setdefault(path, []).append((first, first + count - 1) if count else
                                            (first, first + 1))
            skip = int(m[1] or 1) + count
        elif line.startswith('--- '):
            was = line[4:].rstrip('\t')
        elif line.startswith('+++ '):  # a file that went has its old name alone
            name = line[4:].rstrip('\t')
            path = (was if name == '/dev/null' else name)[2:]
    return out


def lines_away(text, changed, quoted):
    """How many lines the nearest of `changed` (hunks' answer) is from the code `quoted` in `text`,
    0 for one in it or when it is not there; None when nothing changed."""
    if not changed:
        return None
    at = text.find(quoted)
    if at < 0:
        return 0
    first = text.count('\n', 0, at) + 1
    last = first + quoted.rstrip('\n').count('\n')
    return min(max(a - last, first - b, 0) for a, b in changed)


class Closing:
    """What is kept of the entries that --since selected, and `left`, {spec: {why not: [index]}}.
    `near`: --near-hunks's number, or None; `never`: whether --only never-ran was given; `save`:
    where the runs keep their verdicts, when elsewhere."""

    def __init__(self, root, rev, near, never, state=None, save=None):
        self.root, self.near, self.state, self.save = root, near, state, save
        self.old = []  # the entries that main has too and that are left out
        self.never = 0  # how many of them no run on this machine is known of; report() counts
        base = since.git_lines(['merge-base', rev, 'HEAD'], root)
        self.base = base[0] if base else rev  # whose specs hold the old entries
        self.verdicts = None
        if never:
            missing = unproven.unproven(root, self.base, save)[0]
            self.verdicts = {(spec, index): verdict for spec, index, verdict in missing}
        self.lines, self.left = {}, {}
        self.kept, self.of = collections.Counter(), 0

    @functools.cached_property
    def changed(self):
        """The changed lines of each file since the merge base."""
        return every_differing(self.base, self.root)

    def distance(self, m):
        """How many lines the nearest changed line is from the entry's own code, 0 for one in it;
        None when its file has no changed line. 0 also when the code is not in the changed file: the
        entry runs, and that says so."""
        path = since.relative(m['file'], self.root)
        if path not in self.lines:
            text = reasons.reads(os.path.join(self.root, path)) or ''
            self.lines[path] = text, self.changed.get(path)
        text, changed = self.lines[path]
        return lines_away(text, changed, m['from'])

    def why_not(self, spec, index, m, fresh):
        """None for an entry that runs, else why it is left out. Counts the ones that run."""
        if fresh:
            if self.verdicts is None:
                return 'the branch added it; --only %s takes those that no run saw pass' % NEVER
            if (spec, index) not in self.verdicts:
                return 'the branch added it, and it has passed'
            last = self.verdicts[spec, index]
            if last == unproven.SKIPS:
                return last
            self.kept['whose last run did not pass' if last else 'that never ran'] += 1
            return None
        if self.near is None:
            return 'the branch did not add it; --near-hunks N takes those near a change'
        if 'case' in self.state.all[id(m)] and reasons.narrowed(m):
            self.kept['whose case changed'] += 1
            return None
        far = self.distance(m)
        if far is None:
            return 'no line of its own file changed; because: ' + self.state.told(m)
        if far > self.near:
            return 'no changed line within %d of its own; because: %s' % (
                self.near, self.state.told(m))
        self.kept['near a changed line'] += 1
        return None

    def keep(self, path, muts, chosen):
        """Those of `chosen`, [(index, entry)] of the spec `path` (whose list is `muts`), that
        run."""
        spec, out = since.relative(path, self.root), []
        fresh = {id(m) for m in specs.entries_since(path, muts, self.base, self.root)}
        for i, m in chosen:
            self.of += 1
            why = self.why_not(spec, i, m, id(m) in fresh)
            if why:
                self.left.setdefault(spec, {}).setdefault(why, []).append(i)
                self.old += [] if id(m) in fresh else [m]
            else:
                out.append((i, m))
        return out

    def dropped(self):
        return self.of - sum(self.kept.values())

    def report(self, whole):
        """The lines that say what is left out: with `whole` each entry, then the count."""
        out = ['mutate: left out: %s: %s: %s' % (spec, specs.ranges(indices), why)
               for spec, whys in sorted(self.left.items()) for why, indices in whys.items()
               ] if whole else []
        said = ', '.join('%d %s' % (n, why) for why, n in self.kept.most_common())
        if self.near is not None and self.old:
            self.never = len(self.old) - len(
                unproven.on_this_machine(self.old, self.root, self.save))
        return out + ['mutate: %d of %d entries%s; %d left out%s%s' % (
            sum(self.kept.values()), self.of, ': ' + said if said else '', self.dropped(),
            oracle.NO_RUN % self.never if self.never else '',
            '' if whole or not self.dropped() else ' (--list names each with its reason)')]
