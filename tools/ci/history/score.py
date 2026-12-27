"""What the history says of each test or mutation entry (facts), what a run of it is worth
(score), and the order a sample takes them in (rank).

The score adds, in order of weight (WEIGHTS):
  never    it has no result at its current fingerprint (or its fingerprint is not known)
  fixed    its last result failed (a failure, crash, timeout, survivor or invalid mutant)
           and its fingerprint changed since: a fix to verify
  flaky    at one fingerprint it has both passed and failed: a rerun tells more
  age      the days since its last run, over AGE_DAYS, at most 1: what ran longest ago
A sample takes items by score over expected seconds (build and run, as the packer prices
them), times a seeded random factor of up to JITTER more, so equal ones rotate. While any
item that a sample of its length can reach has never run at its current code, a settled
item (passed at its current fingerprint, not flaky) is not taken again: every one gets its
run before any gets a second."""
import random
import statistics

from .store import BAD, GOOD, NEUTRAL

WEIGHTS = {'never': 8.0, 'fixed': 4.0, 'flaky': 2.0, 'age': 1.0}
AGE_DAYS = 14.0
JITTER = 0.25
DAY = 86400.0


class Facts:
    """What the results `rows` (oldest first; dicts with outcome, at, seconds, fingerprint)
    of one item say, its current fingerprint being `current` (None: not known)."""

    def __init__(self, rows, current, now):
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
        self.age_days = (now - self.last_at) / DAY if self.last_at is not None else None
        # Passed at the code it has now and never seen to flake: nothing to learn soon.
        self.settled = self.at_current and not self.flaky and not self.failed_last


def score(f):
    """(value, [the rules that hold]) of Facts `f`."""
    why, value = [], 0.0
    if not f.at_current:
        value += WEIGHTS['never']
        why.append('never at its code' if f.runs == 0 or f.current is not None
                   else 'its code is not known')
    if f.fixed:
        value += WEIGHTS['fixed']
        why.append('failed, changed since')
    if f.flaky:
        value += WEIGHTS['flaky']
        why.append('flaky')
    age = 1.0 if f.age_days is None else min(1.0, max(0.0, f.age_days) / AGE_DAYS)
    value += WEIGHTS['age'] * age
    if f.age_days is None:
        why.append('never ran')
    else:
        why.append('last ran %.1f d ago' % f.age_days)
    return value, why


def rank(items, seed, reachable=None):
    """`items` [(key, Facts, cost seconds)] in the order a sample takes them: [(key,
    priority, score, [why])]. `reachable(key)` says whether a sample can reach the item
    at all (its cost fits); while one that can is not at its code, settled ones are left
    out."""
    rng = random.Random(seed)
    reachable = reachable or (lambda _: True)
    pending = any(not f.at_current and reachable(k) for k, f, _ in items)
    out = []
    for key, f, cost in sorted(items, key=lambda x: x[0]):  # the seed's draws by key
        jitter = 1 + JITTER * rng.random()
        if pending and f.settled:
            continue
        value, why = score(f)
        out.append((key, value / max(cost, 0.05) * jitter, value, why))
    out.sort(key=lambda x: (-x[1], x[0]))
    return out
