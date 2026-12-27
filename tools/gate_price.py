"""What `check.py gate` would cost: the line it says first, and what it says in place of running
when that is likely more than the time for the end of a batch. The times are those that gates
kept (tools/gate_record.py), of this checkout, else of the repository's others.

The first time that a step takes in a checkout holds a build from nothing; the later ones are
mostly of tests. So a step that this checkout never ran is priced by the others' first times, one
that it ran once by their later ones, and one that it ran more often by its own. It is a rough
price, by how busy the machine is and what ccache holds: over 27 first gates of a checkout half
were within 30 %, and the others from a quarter of the real time to 1.6 times it; over 20 second
ones half were within 20 %. The two that were run to see were cold ones of 10 and 26 minutes,
priced at 4 and 13: with 3 jobs beside other workers, the price is too low.

A time that was kept with the load and the jobs of its run (beside.json) is made that of the present
ones. A build from nothing takes as many times longer as it has fewer jobs: eight builds of a small
component's gate, without ccache, took 1.9 to 3 times as long with 1 job as with 3, and as long in
all three at a time as one after another (13 minutes; 2026-12-26). More than 8 jobs were not
measured and count as 8. A later time is mostly of tests, which 2 and 32 jobs gave the same 4 s.
The lint step is mostly clang-tidy, which has jobs of its own (tidy.json): 12 sources took 11.8 s
one after another and 3.4 s four at a time (2026-12-27). A load over the number of processors makes
any of them longer in proportion: arithmetic, not measured.

Jobs are never more than the processors that the gate may use (tools/processors.py). One under
`taskset` with 4 of 32 once counted as 32 jobs: it was priced at 11 min 33 s and took 21 min 46
s."""
import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_progress  # noqa: E402  how seconds are printed
import gate_reach  # noqa: E402  how a list is cut
import gate_record  # noqa: E402  the times
import processors  # noqa: E402  how many this gate may use
from mutate import times as mutate_times  # noqa: E402  the repository's other checkouts

# The time for the whole end of a batch (`CLAUDE.md`, "Three tiers"), and the upper estimate from
# which a component of several is better gated before the end (.claude/agents/vtr-worker.md, "More
# changes between tests").
LIMIT, NEAR = 20 * 60, 15 * 60
# The steps whose first time is mostly a build, and the most jobs that make one shorter here.
BUILDS = ('tests', 'link', 'standalone', 'consumer', 'models', 'sizes')
MOST_JOBS = 8


def present(env=os.environ):
    """(the load of the last 5 minutes, the jobs of a build), as gate_record.took notes them."""
    return os.getloadavg()[1], processors.build_jobs(env)


def kept(root, now, tidy):
    """{step: its times in the checkout `root`, oldest first}, each that has its load and jobs
    made the time with those of `now`, and with `tidy` clang-tidy at a time."""
    beside, tidied = (gate_record.load(root, n) for n in ('beside.json', 'tidy.json'))
    out = {}
    for step, times in gate_record.load(root, 'times.json').items():
        runs = beside.get(step, [])[-len(times):]
        runs = [None] * (len(times) - len(runs)) + runs
        first = 0 if step.split()[0] in BUILDS and len(times) < gate_record.KEPT else None
        out[step] = [seconds * factor(run, now, i == first) if run else seconds
                     for i, (seconds, run) in enumerate(zip(times, runs))]
        was = tidied.get(step, [])[-len(times):]
        for i, n in enumerate(was, len(times) - len(was)):
            if n:
                out[step][i] *= fewer(n, tidy)
    return out


def factor(then, now, builds):
    """How many times as long a step takes with the load and jobs `now` as with those `then`."""
    crowd = [max(1, load / os.cpu_count()) for load, _ in (then, now)]
    return crowd[1] / crowd[0] * (fewer(then[1], now[1]) if builds else 1)


def fewer(then, now):
    """How many times as long something takes with `now` jobs as with `then`."""
    a, b = (min(max(1, int(n)), MOST_JOBS) if str(n).isdigit() else MOST_JOBS
            for n in (then, now))
    return a / b


class Times:
    """The seconds of a gate's steps by the records of the checkout `root` and, for what it never
    ran, of the checkouts `others` (by default the repository's; none in a test, whose records
    are in one place), as they would be `now`: (the load, the jobs), with `tidy` clang-tidy at a
    time."""

    def __init__(self, root, others=None, now=None, tidy=None):
        if others is None:
            others = [] if gate_record.WHERE else mutate_times.worktrees(root)
        now, tidy = now or present(), tidy or processors.tidy_jobs()
        self.own = kept(root, now, tidy)
        # step: the oldest time that each other checkout kept, and the middle one of the rest
        self.first, self.later = {}, {}
        for other in others:
            for step, times in kept(other, now, tidy).items():
                self.first.setdefault(step, []).extend(times[:1])
                if times[1:]:
                    self.later.setdefault(step, []).append(statistics.median(times[1:]))

    def of(self, step):
        """(at least, at most, likely) seconds, or None: this checkout's times of the step, else
        the middle half of the others', else the middle one of what is most like it."""
        if self.own.get(step):
            times = self.own[step]
            if len(times) == 1 and self.later.get(step):
                again = min(times[0], statistics.median(self.later[step]))
                return again, times[0], again
            return min(times), max(times), statistics.median(times)
        if self.first.get(step):
            times = sorted(self.first[step])
            return times[len(times) // 4], times[-1 - len(times) // 4], statistics.median(times)
        like = self.like(step)
        return (statistics.median_low(like),) * 3 if like else None

    def like(self, step):
        """The times most like those of a step that nobody timed: of the component's tests on
        other presets of the sort (built for this system, or images), else a time for each other
        component, here and in the other checkouts. This checkout's alone may be of one component
        that waits for minutes: three small ones were once priced so, at 8 min 56 s for 16 s."""
        if step.startswith('link probe '):  # each has a preset, and no other is like it
            return []
        times = {s: self.own.get(s) or self.first[s] for s in {**self.first, **self.own}}
        if step.startswith('tests '):
            _, preset, name = step.split(' ', 2)
            same = [statistics.median(ts) for s, ts in times.items() if s.startswith('tests ') and
                    s.split(' ', 2)[2] == name and image(s.split()[1]) == image(preset)]
            if same:
                return same
        return [statistics.median(ts) for s, ts in times.items() if kind(s) == kind(step)]

    def sum(self, steps):
        """(at least, at most, likely, the steps without any time)."""
        known = {s: self.of(s) for s in steps}
        low, high, likely = (sum(t[i] for t in known.values() if t) for i in range(3))
        return low, high, likely, [s for s, t in known.items() if not t]

    def likely(self, steps):
        return self.sum(steps)[2]

    def guessed(self, steps):
        """How many of `steps` no gate timed, so that they have the time of another preset or of
        other components: one with many programs takes several times that."""
        return sum(not (self.own.get(s) or self.first.get(s)) and self.of(s) is not None
                   for s in steps)


def kind(step):
    """A step without its component: `tests linux-gcc arena` is `tests linux-gcc`."""
    words = step.split()
    return ' '.join(words[:2] if words[0] == 'tests' else words[:1])


def image(preset):
    """Whether the preset's tests boot images in QEMU, which take their own time."""
    return preset.startswith(('kvm-', 'qemu-'))


def line(times, steps):
    """What the gate says first: the time of `steps`."""
    low, high, likely, unknown = times.sum(steps)
    if len(unknown) == len(steps):
        return 'estimate: none, no step like these was timed on this machine'
    if 2 * len(unknown) >= len(steps) and likely <= LIMIT:
        # A sum of the few others reads as the gate's time.
        return 'estimate: none, %d of %d steps were never timed: %s' % (
            len(unknown), len(steps), gate_reach.list_some(unknown, 4))
    say = gate_progress.seconds
    text = 'estimate: %s for %d steps' % (say(likely) if say(low) == say(high) else
                                          'likely %s (%s to %s)' % (say(likely), say(low),
                                                                    say(high)), len(steps))
    guessed = times.guessed(steps)
    if guessed:
        text += ', %d of them guessed from other presets or components' % guessed
    if unknown:
        text += ', and %s, never timed' % gate_reach.list_some(unknown, 4)
    first = sum(not times.own.get(s) for s in steps) - len(unknown)
    if first:
        text += '; %d of them run here for the first time, which has taken up to 4 times as ' \
                'long' % first
    return text


def heaviest(times, steps, each):
    """The component of several that takes longest, when `steps` may take over NEAR, else None: it
    goes first on its own, beside work on the others. `each`: as for `over`."""
    if len(each) < 2 or times.sum(steps)[1] <= NEAR:
        return None
    return max(each, key=lambda n: times.likely(each[n]))


def over(times, steps, each):
    """None when `steps` likely fit in LIMIT; else (why the gate does not start, the components
    of a part of it that fits, the rest). `each`: {component: its own steps}; every call runs
    those of `steps` that are nobody's."""
    if times.likely(steps) <= LIMIT:
        return None
    dear = sorted(steps, key=lambda s: -times.likely([s]))[:3]
    why = 'likely over the %d minutes for the end of a batch; the longest steps: %s' % (
        LIMIT // 60, ', '.join('%s %s' % (s, gate_progress.seconds(times.likely([s])))
                               for s in dear))
    seconds = times.likely(set(steps) - {s for own in each.values() for s in own})
    part = []
    for name, own in each.items():
        if seconds + times.likely(own) <= LIMIT:
            seconds += times.likely(own)
            part.append(name)
    return why, part, [n for n in each if n not in part]
