"""What `check.py gate` would cost: the line it says first, and what it says in place of running
when that is likely more than the time for the end of a batch. The times are those that gates
kept (tools/gate_record.py), of this checkout, else of the repository's others.

The first time that a step takes in a checkout holds a build from nothing; the later ones are
mostly of tests. So a step that this checkout never ran is priced by the others' first times, one
that it ran once by their later ones, and one that it ran more often by its own. It is a rough
price, by how busy the machine is and what ccache holds: over 27 first gates of a checkout half
were within 30 %, and the others from a quarter of the real time to 1.6 times it; over 20 second
ones half were within 20 %. The two that were run to see were cold ones of 10 and 26 minutes,
priced at 4 and 13: with 3 jobs beside other workers, the price is too low."""
import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gate_progress  # noqa: E402  how seconds are printed
import gate_reach  # noqa: E402  how a list is cut
import gate_record  # noqa: E402  the times
from mutate import times as mutate_times  # noqa: E402  the repository's other checkouts

# The time for the whole end of a batch (`CLAUDE.md`, "Three tiers").
LIMIT = 20 * 60


class Times:
    """The seconds of a gate's steps by the records of the checkout `root` and, for what it never
    ran, of the checkouts `others` (by default the repository's; none in a test, whose records
    are in one place)."""

    def __init__(self, root, others=None):
        if others is None:
            others = [] if gate_record.WHERE else mutate_times.worktrees(root)
        self.own = gate_record.load(root, 'times.json')
        # step: the oldest time that each other checkout kept, and the middle one of the rest
        self.first, self.later = {}, {}
        for other in others:
            for step, times in gate_record.load(other, 'times.json').items():
                self.first.setdefault(step, []).extend(times[:1])
                if times[1:]:
                    self.later.setdefault(step, []).append(statistics.median(times[1:]))

    def of(self, step):
        """(at least, at most, likely) seconds, or None: this checkout's times of the step, else
        the middle half of the others', else the middle one of its kind here, else there."""
        if self.own.get(step):
            times = self.own[step]
            if len(times) == 1 and self.later.get(step):
                again = min(times[0], statistics.median(self.later[step]))
                return again, times[0], again
            return min(times), max(times), statistics.median(times)
        if self.first.get(step):
            times = sorted(self.first[step])
            return times[len(times) // 4], times[-1 - len(times) // 4], statistics.median(times)
        if not step.startswith('link probe '):  # each has a preset, and no other is like it
            for table in (self.own, self.first):
                like = [t for s, ts in table.items() if kind(s) == kind(step) for t in ts]
                if like:
                    return (statistics.median_low(like),) * 3
        return None

    def sum(self, steps):
        """(at least, at most, likely, the steps without any time)."""
        known = {s: self.of(s) for s in steps}
        low, high, likely = (sum(t[i] for t in known.values() if t) for i in range(3))
        return low, high, likely, [s for s, t in known.items() if not t]

    def likely(self, steps):
        return self.sum(steps)[2]

    def guessed(self, steps):
        """How many of `steps` no gate timed, so that they have the time of other components: one
        with many programs takes several times that."""
        return sum(not (self.own.get(s) or self.first.get(s)) and self.of(s) is not None
                   for s in steps)


def kind(step):
    """A step without its component: `tests linux-gcc arena` is `tests linux-gcc`."""
    words = step.split()
    return ' '.join(words[:2] if words[0] == 'tests' else words[:1])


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
        text += ', %d of them guessed from other components' % guessed
    if unknown:
        text += ', and %s, never timed' % gate_reach.list_some(unknown, 4)
    first = sum(not times.own.get(s) for s in steps) - len(unknown)
    if first:
        text += '; %d of them run here for the first time, which has taken up to 4 times as ' \
                'long' % first
    return text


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
