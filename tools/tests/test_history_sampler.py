"""tools/ci/history/sampler.py: the parts of a sample (the longest waiting, the settled,
the rest by priority) and the rotation, which is the sampler itself on a simulated clock,
compared with runs of the real one over a fixture store. Every store is a temporary file.
Mutations: tools/tests/history_mutations.json."""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from ci.history import history, pack, sampler, score, store  # noqa: E402

assert Path(sampler.__file__).resolve() == ROOT / 'tools/ci/history/sampler.py'

DAY = 86400.0
NOW = 1_800_000_000.0
JOBS = 8
AVAILABLE = 290.0  # what a 300 s sample leaves: STOP is 10 s


def facts(rows, current='F', seen=None):
    full = [dict({'seconds': 1.0, 'fingerprint': 'F'}, **r) for r in rows]
    return score.Facts(full, current, NOW, seen)


def cheap(n, build=16.0):
    """`n` fresh items (never run, listed now) of `build` CPU-seconds of their own each:
    alone 15 + 1.5 * (build / 8 + 0.1)."""
    keys = ['c%03d' % i for i in range(n)]
    return ([(k, facts([], seen=NOW)) for k in keys],
            {k: ({'build ' + k: build}, [0.1]) for k in keys})


def run_at(days_ago, fingerprint='E'):
    return [{'outcome': 'passed', 'at': NOW - days_ago * DAY, 'fingerprint': fingerprint}]


class ShareTest(unittest.TestCase):
    """Each part of a sample by itself: the wait's growth is off where it would take the
    same items by priority."""

    def choose(self, items, work, seed=1):
        return sampler.choose(items, work, AVAILABLE, seed, JOBS)

    def test_the_longest_waiting_take_their_fifth_however_dear(self):
        # o1, o2, o3 waited 10, 9 and 8 days, 10 s of build each (alone 30.15 s, two 45.15,
        # three 60.15); 120 fresh cheap ones would fill the sample by priority.
        olds = [('o%d' % i, facts(run_at(11 - i))) for i in (1, 2, 3)]
        items, work = cheap(120)
        work.update({k: ({'build ' + k: 80.0}, [0.1]) for k, _ in olds})
        with patch.object(score, 'WAIT_PER_HOUR', 0.0):
            ch = self.choose(olds + items, work)
        waited = [k for k, share in ch.picks if share == 'waited']
        # 45.15 s of the 58 s share; o3 over it, and four cheap ones (6 s) in what is left.
        self.assertEqual(waited, ['o1', 'o2', 'c000', 'c001', 'c002', 'c003'])
        self.assertNotIn('o3', ch.keys())
        self.assertEqual({share for _, share in ch.picks[6:]}, {'priority'})
        self.assertGreater(ch.left['did not fit beside the picks'], 0)

    def test_the_longest_waiting_is_taken_at_three_fifths_of_the_budget(self):
        # Alone 15 + 1.5 * (848 / 8 + 0.1) = 174.15 s, 60 % of the 290 s.
        old = ('old', facts(run_at(10)))
        items, work = cheap(120)
        work['old'] = ({'build old': 848.0}, [0.1])
        self.assertAlmostEqual(sampler.Costs(work, JOBS).alone['old'][1], 174.15)
        with patch.object(score, 'WAIT_PER_HOUR', 0.0):
            ch = self.choose([old] + items, work)
        self.assertEqual(ch.picks[0], ('old', 'waited'))
        # The control: one that costs more than the whole budget is left out.
        work['old'] = ({'build old': 8 * 200.0}, [0.1])
        with patch.object(score, 'WAIT_PER_HOUR', 0.0):
            ch = self.choose([old] + items, work)
        self.assertNotIn('old', ch.keys())
        self.assertEqual(ch.left['costs more than the whole sample'], 1)

    def test_settled_items_take_a_tenth_the_longest_unrun_first(self):
        # Passed at their code 20, 10 and 5 days ago, 5 s of build each; 120 fresh cheap
        # ones fill the rest. The cheap ones' share takes 14 (57.15 s), the settled share
        # 29 s more, which holds all three (79.65 s).
        settled = [('s%d' % i, facts(run_at(d, 'F'))) for i, d in ((3, 5), (1, 20), (2, 10))]
        items, work = cheap(120)
        work.update({k: ({'build ' + k: 40.0}, [0.1]) for k, _ in settled})
        ch = self.choose(settled + items, work)
        got = [k for k, share in ch.picks if share == 'settled']
        self.assertEqual(got, ['s1', 's2', 's3'])
        self.assertEqual([share for _, share in ch.picks[:15]], ['waited'] * 14 + ['settled'])
        # The control: without them the priority part takes no settled item.
        self.assertFalse(any(f.settled for k, f in items))


    def test_a_step_two_items_share_is_neither_s_own(self):
        # Each alone 15 + 1.5 * (100 + 1) = 166.5, both too: the shared step counts once.
        work = {'x': ({'shared': 800.0}, [1.0]), 'y': ({'shared': 800.0}, [1.0]),
                'z': ({'own': 800.0}, [1.0])}
        self.assertEqual(pack.floors(work, JOBS), {'x': 0.0, 'y': 0.0, 'z': 150.0})
        items = [(k, facts([], seen=NOW)) for k in work]
        ch = sampler.choose(items, work, 170, 1, JOBS)
        self.assertEqual(sorted(ch.keys()), ['x', 'y'])
        self.assertEqual(ch.left['did not fit beside the picks'], 1)


class FixtureStore(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.db = store.connect(os.path.join(self.tmp.name, 'h.db'))

    def history(self, keys, work):
        h = history.History(str(ROOT), self.db, state=object(), specs=[], now=NOW)
        h.work = lambda items: {it.key: work[it.key] for it in items}
        items = [history.Item(k, 'ctest', 'linux-gcc', k) for k in keys]
        for it in items:
            it.current = 'F'
        return h, items

    def record(self, h, picks, at):
        with store.Write(self.db):
            store.add_results(self.db, [dict(kind='ctest', item=it.key, preset='linux-gcc',
                                              name=it.name, outcome='passed', at=at,
                                              fingerprint=it.current, source='sample')
                                         for it in picks])

    def real_samples(self, h, items, count, seed, interval, churn=False):
        """The keys `count` samples of the real sampler took, one each `interval`, each
        pick recorded as passed at its current code; with `churn`, every item's code
        changes before each sample."""
        runs = []
        for n in range(count):
            h.now = NOW + n * interval
            if churn:
                for it in items:
                    it.current = 'F%d' % n
            h.facts(items)
            picks, ch, _ = history.plan(h, items, 300, seed + n)
            self.record(h, picks, h.now)
            runs.append([p.key for p in picks])
        return runs


class RotationTest(FixtureStore):
    def test_rotation_is_what_the_real_sampler_takes_sample_after_sample(self):
        keys = ['t%d' % i for i in range(9)]
        # Each 75 s of build of its own (alone 129 s): two fit a sample, three do not; t0
        # and t1 passed at their code before, t2 at another an hour ago; the store listed
        # t3 an hour ago, the rest now.
        work = {k: ({'build ' + k: 600.0}, [1.0]) for k in keys}
        h, items = self.history(keys, work)
        self.record(h, items[:2], NOW - 5 * DAY)
        items[2].current = 'G'
        self.record(h, items[2:3], NOW - 3600)
        items[2].current = 'F'
        h.now = NOW - 3600
        h.facts(items[3:4])
        h.now = NOW
        h.facts(items)
        self.assertEqual([it.facts.since for it in items[2:5]], [NOW - 3600, NOW - 3600, NOW])
        interval = DAY / 12
        r = history.rotation(h, items, work, 300, per_day=12, seed=7)
        self.assertEqual(r.samples, len(r.runs))
        self.assertGreater(r.samples, 3)
        since = {it.key: it.facts.since for it in items if it.facts.pending}
        real = self.real_samples(h, items, len(r.runs), 7, interval)
        self.assertTrue(r.runs == real, (r.runs, real))
        # The longest wait: from an item's start to the sample that ran it, the last ones
        # waiting longest.
        first = {k: next(n for n, run in enumerate(real) if k in run) for k in since}
        longest = max((NOW + first[k] * interval - since[k], k) for k in since)
        self.assertEqual(r.longest, longest)
        self.assertGreaterEqual(longest[0], 3 * interval)  # a late one, the clock's

    def test_an_item_whose_code_changes_before_every_sample_is_still_reached(self):
        # x, 100 s of build (alone 165 s), ran a day ago; 60 cheap ones of 3 s fill a
        # sample. Every item's code changes before each sample, so all are always pending.
        keys = ['c%02d' % i for i in range(60)]
        work = {k: ({'build ' + k: 24.0}, [0.1]) for k in keys}
        work['x'] = ({'build x': 800.0}, [0.1])
        h, items = self.history(keys + ['x'], work)
        self.record(h, items[-1:], NOW - DAY)
        runs = self.real_samples(h, items, 12, 3, DAY / 12, churn=True)
        took = [n for n, run in enumerate(runs) if 'x' in run]
        gaps = [b - a for a, b in zip([-1] + took, took + [12])]
        self.assertLessEqual(max(gaps), 3, runs)


if __name__ == '__main__':
    unittest.main()
