#!/usr/bin/env python3
"""../../connections.py with rates that are made up here: in which order it tries the settings, and
which it takes. No server, no database and no load tool runs.

Usage: connections_test.py
"""
import contextlib
import io
import json
import os
import sys
import tempfile
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import compare_test  # noqa: E402
import connections  # noqa: E402
import suite  # noqa: E402

MS = 1_000_000
COLLECTOR = 'DOTNET_GCDynamicAdaptationMode'


class MadeUp(connections.Sweep):
    """`rate_of` is a function of (words, start), which gives the rate of each run or, for more
    than one, a list; None: the load fails. `late` is the P99 at a set rate by words and start."""

    def __init__(self, folder, rate_of, late=lambda words, start: MS, division='1/2/4',
                 servers=('tokio',), short=False, busy_at=()):
        base = suite.Suite(folder, suite.Division(division, list(range(0, 16, 2))), list(servers),
                           ['http1'], 1, {name: __file__ for name in suite.SERVERS}, [])
        base.load, base.look, base.ask = __file__, lambda: None, self.ask
        base.running = self.running
        super().__init__(base, short)
        self.rate_of, self.late, self.busy_at = rate_of, late, busy_at
        self.started, self.asked = [], []

    @contextlib.contextmanager
    def running(self, name):
        its = self.base.given[name]
        self.started.append((*its['arguments'], *its['environment']))
        yield types.SimpleNamespace(words=self.started[-1])

    def ask(self, name, shop, way, said, *options):
        said.write('load: something\n')
        options = dict(zip(options[::2], options[1::2], strict=True))
        start = self.started.count(shop.words) - 1
        self.asked.append((shop.words, options))
        rate, ns = self.rate_of(shop.words, start), self.late(shop.words, start)
        if rate is None:
            return 1
        if '--rate' in options:
            rate = int(options['--rate'])
        rates = rate if isinstance(rate, list) else [rate] * int(options.get('--runs', 1))
        its = compare_test.result(rates, ns, seconds=10)
        if (shop.words, start) in self.busy_at and '--rate' not in options:
            its['loads'][0]['doubts'] = ['the server stood in line', 'the tool stood in line']
        else:  # a server's threads also wait for each other
            its['loads'][0]['doubts'] = ['the server stood in line']
        suite.keep_json(options['--result'], its)
        return 0


def by_table(table, otherwise=1000):
    return lambda words, start: table.get(words, otherwise)


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='connections-test-')
        self.addCleanup(folder.cleanup)
        self.folder = os.path.join(folder.name, 'sweep')
        self.addCleanup(setattr, connections.readable, 'read', connections.readable.read)
        connections.readable.read = suite.read_json  # what is made up lacks the pieces of a run
        self.addCleanup(setattr, suite, 'wait_for_quiet', suite.wait_for_quiet)
        suite.wait_for_quiet = lambda: ''
        self.addCleanup(setattr, connections.lock, 'measuring', connections.lock.measuring)
        connections.lock.measuring = lambda *_, **__: contextlib.nullcontext()

    def run_it(self, *args, **options):
        self.sweep = MadeUp(self.folder, *args, **options)
        with contextlib.redirect_stdout(io.StringIO()) as said:
            well = self.sweep.run()
        with open(os.path.join(self.folder, 'settings.json'), encoding='utf-8') as f:
            kept = json.load(f)
        division = self.sweep.base.division
        self.assertEqual(kept['division'], [division.server, division.tool, division.databases])
        return well, kept['servers'], said.getvalue()

    def test_the_best_three_get_a_second_start_and_the_best_two_take_turns_at_the_end(self):
        a, b, c, d = (connections.most(n) for n in (16, 32, 64, 100))
        rates = by_table({a: 1960, b: 2000, c: 1950, d: 1940})
        well, chosen, _ = self.run_it(rates, servers=('vtr',))
        self.assertTrue(well)
        self.assertEqual(chosen, {'vtr': {'arguments': list(b), 'environment': {}, 'note': ''}})
        self.assertEqual(self.sweep.started,
                         [*connections.SETTINGS['vtr'], c, b, a, b, a, a, b])
        full, calm = self.sweep.asked[-2][1], self.sweep.asked[-1][1]
        self.assertEqual((full['--runs'], calm['--rate']), ('2', '1000'))

    def test_a_third_setting_that_is_far_behind_gets_no_second_start(self):
        a, b, c = (connections.most(n) for n in (16, 32, 64))
        for third, starts in ((1699, [c, b]), (1700, [c, b, a])):
            with self.subTest(third=third):
                self.folder += '-more'
                self.run_it(by_table({a: third, b: 2000, c: 1900}), servers=('vtr',))
                self.assertEqual(self.sweep.started[len(connections.SETTINGS['vtr']):-4], starts)

    def test_the_runs_at_the_end_decide_and_not_the_luck_before(self):
        lucky, steady = connections.most(4), connections.most(32)
        _, chosen, _ = self.run_it(
            lambda words, start: {lucky: (9000, 8000, [900, 3000], [900, 900]),
                                  steady: [2100] * 4}.get(words, [1000] * 4)[start],
            servers=('vtr',))
        self.assertEqual(chosen['vtr']['arguments'], list(steady))

    def test_one_thread_takes_turns_with_the_best_on_one_processor(self):
        fast, second = connections.most(8, 2), connections.most(16, 4)
        one = (*fast, '--current-thread')
        # First slower in one run than the others are, and faster in the mean; then the opposite.
        for rates, taken in ((([1900, 2300], 2300), one), (([2500, 1500], 1500), fast)):
            with self.subTest(rates=rates):
                self.folder += '-more'
                _, chosen, _ = self.run_it(
                    lambda words, start, rates=rates: rates[start] if words == one else
                    {fast: 2000, second: 1900}.get(words, 1000))
                self.assertEqual(self.sweep.started[-6:], [fast, second, one, one, second, fast])
                self.assertEqual(chosen['tokio']['arguments'], list(taken))

    def test_the_collector_with_all_its_heaps_is_tried_on_more_processors(self):
        fast = connections.most(64)
        rates = by_table({fast: 2000, (*fast, COLLECTOR): 2500})
        _, chosen, _ = self.run_it(rates, division='2/2/4', servers=('aspnet',))
        self.assertEqual(chosen, {'aspnet': {'arguments': list(fast), 'note': '',
                                             'environment': {COLLECTOR: '0'}}})
        self.folder += '-more'
        self.run_it(rates, servers=('aspnet',))
        self.assertNotIn((*fast, COLLECTOR), self.sweep.started)

    def test_a_clearly_lower_p99_of_the_other_setting_is_noted(self):
        fast, other = connections.most(16), connections.most(32)
        rates = by_table({fast: 2000, other: 1900})
        for others, noted in (((1.0, 1.4), True), ((0.9, 2.1), False), ((1.7, 1.7), False)):
            with self.subTest(others=others):
                self.folder += '-more'
                late = {fast: [2 * MS] * 2, other: [int(one * MS) for one in others]}
                _, chosen, said = self.run_it(
                    rates, lambda words, start, late=late: late.get(words, [MS] * 2)[start % 2],
                    servers=('vtr',))
                self.assertEqual(chosen['vtr']['arguments'], list(fast))
                self.assertEqual(chosen['vtr']['note'], noted * (
                    'At 1,000 requests a second, half of what it can do, its P99 is 2.00 ms with '
                    'these settings and 1.20 ms with --connections 32, which answers fewer '
                    'requests a second at full load.'))
                self.assertEqual('which answers fewer' in said, noted)

    def test_a_server_that_failed_has_no_settings_and_the_next_one_has(self):
        fails = connections.most(100, 25)
        well, chosen, said = self.run_it(
            lambda words, _: None if words == fails else 1000, servers=('tokio', 'vtr'))
        self.assertFalse(well)
        self.assertEqual(list(chosen), ['vtr'])
        self.assertIn('tokio has no settings: tokio with --connections 100 --lent 25: there was no'
                      ' result: load: something', said)

    def test_what_is_there_is_not_measured_again(self):
        first = self.run_it(by_table({connections.most(8, 4): 2000}))
        again = self.run_it(by_table({}, otherwise=None))
        self.assertEqual(self.sweep.started, [])
        self.assertEqual(first[1], again[1])

    def test_starts_on_a_busy_computer_are_told_and_made_again(self):
        fast, other = connections.most(16), connections.most(32)
        rates = by_table({fast: 2000, other: 1900})
        well, first, said = self.run_it(rates, servers=('vtr',), busy_at=[(other, 0), (fast, 2)])
        self.assertFalse(well)
        self.assertIn('THE COMPUTER WAS BUSY in 2 of 12 starts', said)
        well, again, said = self.run_it(rates, servers=('vtr',))
        self.assertTrue(well)
        self.assertNotIn('BUSY', said)
        self.assertEqual(self.sweep.started, [other, fast])
        self.assertEqual(first, again)

    def test_a_folder_of_another_division_is_refused(self):
        self.run_it(by_table({}))
        with self.assertRaisesRegex(suite.Cannot, 'take a new folder'):
            self.run_it(by_table({}), division='2/2/4')

    def test_a_try_has_two_settings_and_one_start_at_the_end(self):
        self.run_it(by_table({}), servers=('vtr',), short=True)
        two = connections.SETTINGS['vtr'][:2]
        self.assertEqual(self.sweep.started, [*two, *two[::-1], *two])

    def test_all_three_servers_take_less_than_half_an_hour(self):
        for division in ('1/2/4', '2/2/4'):
            sweep = MadeUp(self.folder, None, division=division, servers=tuple(suite.SERVERS))
            self.assertLess(sweep.minutes(), 30)


if __name__ == '__main__':
    unittest.main()
