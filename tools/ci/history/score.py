"""What the history says of each test or mutation entry (facts), what a run of it is worth
(score), and the order a sample takes them in (rank). What a sample takes is sampler.py's.

The score adds, in order of weight (WEIGHTS):
  never    it has no result at its current fingerprint (or its fingerprint is not known)
  fixed    its last result failed (a failure, crash, timeout, survivor or invalid mutant)
           and its fingerprint changed since: a fix to verify
  flaky    at one fingerprint it has both passed and failed: a rerun tells more
  age      the days since its last run, over AGE_DAYS, at most 1: what ran longest ago
An item's priority is its score over its expected seconds (build and run, as the packer
prices them), times a seeded random factor of up to JITTER more, so equal ones rotate,
times its wait: 1 + WAIT_PER_HOUR for each hour a pending item (not at its current code)
has waited. The wait is counted from its last run at any fingerprint, or, never run, from
its first record (a result, or the store's `seen` row): a test whose inputs change between
every two samples keeps its clock."""
import random
import statistics

from .store import BAD, GOOD, NEUTRAL

WEIGHTS = {'never': 8.0, 'fixed': 4.0, 'flaky': 2.0, 'age': 1.0}
AGE_DAYS = 14.0
JITTER = 0.25
DAY = 86400.0
HOUR = 3600.0
# The items of a sample cost from 0.1 s (a unit test) to a minute and more (a QEMU boot):
# 600 times. With 120 an hour a day's wait multiplies a priority by 2881 against a
# minute's 3, 960 times, more than the 600 of the cost and the 1.25 of the jitter (750):
# a 60 s test pending for a day goes before a 0.1 s one pending for a minute. Any item a
# sample can reach overtakes the fresh ones in time: one costing C waits about
# C / c * 1.25 / 120 hours to pass one of cost c that has just become pending.
WAIT_PER_HOUR = 120.0


class Facts:
    """What the results `rows` (oldest first; dicts with outcome, at, seconds, fingerprint)
    of one item say, its current fingerprint being `current` (None: not known), at `now`;
    `seen` is when the store first listed it, for one with no rows."""

    def __init__(self, rows, current, now, seen=None):
        self.now = now
        self.runs = len([r for r in rows if r['outcome'] != 'notrun'])
        self.passes = sum(r['outcome'] in GOOD for r in rows)
        self.failures = sum(r['outcome'] in BAD for r in rows)
        ran = [r for r in rows if r['outcome'] != 'notrun']
        self.last = ran[-1] if ran else None
        self.last_at = self.last['at'] if self.last else None
        self.current = current
        self.at_current = current is not None and any(
            r['fingerprint'] == current for r in ran)
        times = [r['seconds'] for r in ran if r.get('seconds') is not None]
        self.median = statistics.median(times) if times else None
        by_fp = {}
        for r in ran:
            if r['fingerprint'] is not None and r['outcome'] not in NEUTRAL:
                by_fp.setdefault(r['fingerprint'], set()).add(r['outcome'] in GOOD)
        self.flaky = any(len(v) == 2 for v in by_fp.values())
        judged = [r for r in ran if r['outcome'] not in NEUTRAL]
        last_judged = judged[-1] if judged else None
        self.failed_last = bool(last_judged and last_judged['outcome'] in BAD)
        self.fixed = self.failed_last and (current is None or
                                           last_judged['fingerprint'] != current)
        # The start of its wait: its last run at any code, else its first record.
        self.since = self.last_at if self.last_at is not None else (
            rows[0]['at'] if rows else seen if seen is not None else now)

    @property
    def age_days(self):
        return (self.now - self.last_at) / DAY if self.last_at is not None else None

    @property
    def pending(self):
        """Not run at the code it has now."""
        return not self.at_current

    @property
    def settled(self):
        """Passed at the code it has now and never seen to flake: nothing to learn soon."""
        return self.at_current and not self.flaky and not self.failed_last

    @property
    def waited_hours(self):
        return max(0.0, self.now - self.since) / HOUR if self.pending else 0.0

    def ran(self, at, seconds=None):
        """As if it passed at its current code at `at` (sampler.rotation's model)."""
        self.runs += 1
        self.passes += 1
        self.last = {'outcome': 'passed', 'at': at, 'seconds': seconds,
                     'fingerprint': self.current}
        self.last_at = self.since = at
        self.at_current = self.current is not None
        self.failed_last = self.fixed = False


def value(f):
    """The score of Facts `f`, as a number."""
    v = 0.0 if f.at_current else WEIGHTS['never']
    if f.fixed:
        v += WEIGHTS['fixed']
    if f.flaky:
        v += WEIGHTS['flaky']
    age = 1.0 if f.age_days is None else min(1.0, max(0.0, f.age_days) / AGE_DAYS)
    return v + WEIGHTS['age'] * age


def wait_factor(f):
    return 1.0 + WAIT_PER_HOUR * f.waited_hours


def score(f):
    """(value, [the rules that hold]) of Facts `f`."""
    why = []
    if not f.at_current:
        why.append('never at its code' if f.runs == 0 or f.current is not None
                   else 'its code is not known')
    if f.fixed:
        why.append('failed, changed since')
    if f.flaky:
        why.append('flaky')
    if f.age_days is None:
        why.append('never ran')
    else:
        why.append('last ran %.1f d ago' % f.age_days)
    if f.pending and f.waited_hours >= 1 / 60:
        why.append('waited %.1f h' % f.waited_hours)
    return value(f), why


def priority(f, cost, jitter):
    """(the priority, the value) of Facts `f` that costs `cost` seconds."""
    v = value(f)
    return v / max(cost, 0.05) * jitter * wait_factor(f), v


def priorities(items, seed):
    """[(-priority, key)] of `items` [(key, Facts, cost seconds)], whose sorted order is
    rank's; the seed's draws go in the order of the keys."""
    rng = random.Random(seed)
    return [(-priority(f, cost, 1 + JITTER * rng.random())[0], key)
            for key, f, cost in sorted(items, key=lambda x: x[0])]


def rank(items, seed):
    """`items` [(key, Facts, cost seconds)] in the order of their priority: [(key,
    priority, value)]."""
    by = {key: (f, cost) for key, f, cost in items}
    out = []
    for p, key in sorted(priorities(items, seed)):
        out.append((key, -p, value(by[key][0])))
    return out
