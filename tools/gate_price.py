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

What `check.py warm` built has a first time without the build, so such a time is a later one: `tests
linux-asan bcm2835` was once priced by it at 2 min 50 s and took 5 min 0 s (2026-12-28). `warm`
notes what its builds took, and that and the first time are the price of one from nothing.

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
# How many times its likely time a step may take that never ran here. Of the 11 checkouts with
# records on 2026-12-27, one took 1.93 times the price of its first steps and the others 0.67 to
# 1.73; gates that somebody stopped left no record, one of over 2.6 times among them.
COLD = 2
# What the parts of a gate that is too long may take: the load changes until somebody starts one.
ROOM = LIMIT * 9 // 10
# The steps whose first time is mostly a build, and the most jobs that make one shorter here.
BUILDS = ('tests', 'link', 'standalone', 'consumer', 'models', 'sizes')
MOST_JOBS = 8


def present(env=os.environ):
    """(the load of the last 5 minutes, the jobs of a build), as gate_record.took notes them."""
    return os.getloadavg()[1], processors.build_jobs(env)


def kept(root, now, tidy):
    """{step: its times in the checkout `root`, oldest first}, each that has its load and jobs
    made the time with those of `now`, and with `tidy` clang-tidy at a time."""
    beside, tidied, built = (gate_record.load(root, n)
                             for n in ('beside.json', 'tidy.json', 'warm.json'))
    out = {}
    for step, times in gate_record.load(root, 'times.json').items():
        runs = beside.get(step, [])[-len(times):]
        runs = [None] * (len(times) - len(runs)) + runs
        first = 0 if step.split()[0] in BUILDS and len(times) < gate_record.KEPT and \
            not is_built(step, built) else None
        out[step] = [seconds * factor(run, now, i == first) if run else seconds
                     for i, (seconds, run) in enumerate(zip(times, runs))]
        was = tidied.get(step, [])[-len(times):]
        for i, n in enumerate(was, len(times) - len(was)):
            if n:
                out[step][i] *= fewer(n, tidy)
    return out


def is_built(step, built):
    """Whether `check.py warm` built the tests of `step`, by its record `built`."""
    if not step.startswith('tests '):
        return False
    _, preset, name = step.split(' ', 2)
    return name in built.get(preset, ())


def build_time(root, step, now):
    """The seconds of the build from nothing that `check.py warm` made for `step` in the checkout
    `root`, with the load and jobs `now`; None when it noted none."""
    _, preset, name = step.split(' ', 2)
    noted = gate_record.load(root, 'warmed-%s.json' % preset).get(name)
    return noted[0] * factor(noted[1], now, True) if noted else None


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
    time. `counted`: {step: its three seconds} of those whose work can be counted, which are taken
    in place of any record."""

    def __init__(self, root, others=None, now=None, tidy=None, counted=None):
        if others is None:
            others = [] if gate_record.WHERE else mutate_times.worktrees(root)
        now, tidy = now or present(), tidy or processors.tidy_jobs()
        self.own = {**kept(root, now, tidy), **(counted or {})}
        self.built = gate_record.load(root, 'warm.json')  # tools/warm.py's BUILT
        # step: the oldest time that each other checkout kept, and the middle one of the rest.
        # After `check.py warm` the oldest is one of the rest.
        self.first, self.later = {}, {}
        for other in others:
            built = gate_record.load(other, 'warm.json')
            for step, times in kept(other, now, tidy).items():
                oldest, rest = times[:1], times[1:]
                if is_built(step, built):
                    build = build_time(other, step, now)
                    oldest, rest = [build + times[0]] if build is not None else [], times
                if oldest:
                    self.first.setdefault(step, []).extend(oldest)
                if rest:
                    self.later.setdefault(step, []).append(statistics.median(rest))

    def of(self, step):
        """(at least, at most, likely) seconds, or None: this checkout's times of the step, else
        the middle half of the others', by whether `check.py warm` built it here; else the middle
        one of what is most like it, and no less than a later time of the step itself."""
        if self.own.get(step):
            times = self.own[step]
            if len(times) == 1 and self.later.get(step):
                again = min(times[0], statistics.median(self.later[step]))
                return again, times[0], again
            return min(times), max(times), statistics.median(times)
        later = self.later.get(step)
        if times := later if later and is_built(step, self.built) else self.first.get(step):
            times = sorted(times)
            return times[len(times) // 4], times[-1 - len(times) // 4], statistics.median(times)
        like = [*([statistics.median_low(some)] if (some := self.like(step)) else []),
                *([statistics.median(later)] if later else [])]
        return (max(like),) * 3 if like else None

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

    def new(self, steps):
        """The `steps` with a price that never ran in this checkout, and that `check.py warm` did
        not build either."""
        return {s for s in steps if not self.own.get(s) and self.of(s) and
                not is_built(s, self.built)}

    def cold(self, steps):
        """The `new` ones when they are most of those with a price; else none."""
        found = self.new(steps)
        return found if 2 * len(found) > sum(bool(self.of(s)) for s in steps) else set()

    def cost(self, steps, cold):
        """The seconds that a gate goes by: the likely ones, and of a step in `cold` the most."""
        return sum(max(t[1], COLD * t[2]) if s in cold else t[2]
                   for s, t in ((s, self.of(s)) for s in steps) if t)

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
    cold = times.cold(steps)
    if cold:  # "likely 11 min" was read here, of a gate that was stopped after 29
        return 'estimate: %s to %s for %d steps, and the upper one counts: %d of them never ran ' \
               'here%s' % (say(likely), say(times.cost(steps, cold)), len(steps), len(cold),
                           ', and %s, never timed' % gate_reach.list_some(unknown, 4)
                           if unknown else '')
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
    most = max(times.sum(steps)[1], times.cost(steps, times.cold(steps)))
    if len(each) < 2 or most <= NEAR:
        return None
    return max(each, key=lambda n: times.likely(each[n]))


def over(times, steps, each):
    """None when `steps` fit in LIMIT by their `cost`; else (why the gate does not start, the
    components of each part that fits, those that alone may be over it). `each`: {component: its
    own steps}; every call runs those of `steps` that are nobody's. In a part each step that is new
    here has its upper price: they may be most of that part, though not of the whole gate."""
    cold = times.cold(steps)

    def cost(some):
        return times.cost(some, cold)
    if cost(steps) <= LIMIT:
        return None
    dear = sorted(steps, key=lambda s: -cost([s]))[:3]
    why = '%s over the %d minutes for the end of a batch; the longest steps: %s' % (
        'most of its steps never ran here, so perhaps' if cold else 'likely', LIMIT // 60,
        ', '.join('%s %s' % (s, gate_progress.seconds(cost([s]))) for s in dear))
    new = times.new(steps)
    shared = times.cost(set(steps) - {s for own in each.values() for s in own}, new)
    parts, alone = [], []  # [seconds, components] each; the components that no part holds
    for name, own in each.items():
        seconds = times.cost(own, new)
        if shared + seconds > LIMIT:
            alone.append(name)
            continue
        for part in parts:
            if part[0] + seconds <= ROOM:
                part[0] += seconds
                part[1].append(name)
                break
        else:
            parts.append([shared + seconds, [name]])
    return why, [some for _, some in parts], alone
