"""What one sample of a budget takes (choose), and what a run of samples reaches
(rotation), which is choose itself, sample after sample, on a simulated clock.

A sample fills its budget in three parts, with pack.Packer's prediction:
  waited    the pending items (not at their current code) in the order of their wait
            (score.Facts.since, longest first): the first whenever it fits the whole
            budget, whatever its share, then more while the part holds WAIT_SHARE of the
            budget. However costly, the item that has waited longest runs next.
  settled   the items passed at their current code, the longest unrun first, in a further
            SETTLED_SHARE: what the fingerprint misses (the compiler, flags, firmware)
  priority  the rest by score.rank, each that still fits
An item that costs more than the whole budget is named and never taken."""
import copy
import heapq

from . import pack, score

WAIT_SHARE = 0.20
SETTLED_SHARE = 0.10
HUGE = 'costs more than the whole sample'
OVER = 'did not fit beside the picks'
SHARES = ('waited', 'settled', 'priority')


class Choice:
    """picks [(key, share)] in the order taken; left {reason: count}."""

    def __init__(self):
        self.picks, self.left = [], {HUGE: 0, OVER: 0}

    def keys(self):
        return [k for k, _ in self.picks]


class Costs:
    """What `work` says of each item once, for every sample over it: alone {key:
    (predicted seconds alone, the same with the round's fixed cost)}, floors (pack.floors)."""

    def __init__(self, work, jobs=pack.cost.JOBS):
        self.alone = {}
        for k in work:
            p = pack.predicted([k], work, jobs)
            self.alone[k] = (p, pack.dependents.ROUND + p)
        self.floors = pack.floors(work, jobs)


def ordered(pairs):
    """The keys of `pairs` [(order, key)], smallest first, taken lazily: a sample stops
    when its budget is full, long before most."""
    heapq.heapify(pairs)
    while pairs:
        yield heapq.heappop(pairs)[1]


def choose(items, work, available, seed, jobs=pack.cost.JOBS, costs=None):
    """The Choice of `items` [(key, Facts)] for a sample of `available` seconds."""
    costs = costs or Costs(work, jobs)
    ch = Choice()
    reach = [(k, f) for k, f in items if costs.alone[k][1] <= available]
    ch.left[HUGE] = len(items) - len(reach)
    p, taken = pack.Packer(work, jobs, costs.floors), set()
    least = min((costs.floors[k] for k, _ in reach), default=0.0)

    def part(order, limit, share, first_limit=None):
        for i, k in enumerate(order):
            if p.fits(k, first_limit if i == 0 and first_limit is not None else limit):
                ch.picks.append((k, share))
                taken.add(k)
            elif p.room(limit) < least:
                return  # nothing more fits
    part(ordered([(f.since, k) for k, f in reach if f.pending]), WAIT_SHARE * available,
         'waited', first_limit=available)
    part(ordered([(f.last_at, k) for k, f in reach if f.settled]),
         min(available, p.used() + SETTLED_SHARE * available), 'settled')
    rest = [(k, f, costs.alone[k][0]) for k, f in reach if k not in taken]
    for k in ordered(score.priorities(rest, seed)):
        if p.fits(k, available):
            ch.picks.append((k, 'priority'))
        elif p.room(available) < least:
            break
    ch.left[OVER] = len(reach) - len(ch.picks)
    return ch


class Rotation:
    """samples: how many reach every item a sample can (None: not within `cap`);
    unreachable [keys]; longest: (seconds, key) of the longest wait, from an item's
    Facts.since to the sample that ran it (or to the last sample, for one never run);
    runs: the keys each sample took, in order; pending: how many a sample can reach were
    still pending after the last."""

    def __init__(self):
        self.samples, self.unreachable, self.longest, self.runs = None, [], (0.0, None), []
        self.pending = 0


def rotation(items, work, available, seed, start, interval, cap, jobs=pack.cost.JOBS):
    """Samples of `available` seconds every `interval` seconds from `start`, each chosen
    as `choose` chooses with the seed after the last, each pick run (and passed) at its
    current code: until no item a sample can reach is pending, at most `cap` samples.
    `items` [(key, Facts)] are not changed."""
    facts = {k: copy.copy(f) for k, f in items}  # one of each key
    order = sorted(facts.items(), key=lambda x: x[0])
    costs = Costs(work, jobs)
    r = Rotation()
    r.unreachable = [k for k, _ in order if costs.alone[k][1] > available]
    gone = set(r.unreachable)
    began = {k: f.since for k, f in order}
    pending = {k for k, f in order if f.pending and k not in gone}
    now = start
    for n in range(cap):
        if not pending:
            break
        for f in facts.values():
            f.now = now
        ch = choose(order, work, available, seed + n, jobs, costs)
        r.runs.append(ch.keys())
        for k in ch.keys():
            f = facts[k]
            if f.pending and now - began[k] > r.longest[0]:
                r.longest = (now - began[k], k)
            f.ran(now)
            pending.discard(k)
        now += interval
    r.pending = len(pending)
    if not pending:
        r.samples = len(r.runs)
    for k in sorted(pending):
        if now - interval - began[k] > r.longest[0]:
            r.longest = (now - interval - began[k], k)
    return r
