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
DELAY = 'DOTNET_TC_CallCountingDelayMs'


class MadeUp(connections.Sweep):
    """`rate_of` is a function of (words, start), which gives the rate of each run or, for more
    than one, a list; None: the load fails. `late` is the P99 at a set rate by words and start.
    `climbs` has the starts whose server gets faster for ever."""

    def __init__(self, folder, rate_of, late=lambda words, start: MS, division='1/2/4',
                 servers=('tokio',), short=False, busy_at=(), climbs=()):
        base = suite.Suite(folder, suite.Division(division, list(range(0, 16, 2))), list(servers),
                           ['http1'], 1, {name: __file__ for name in suite.SERVERS}, [])
        base.load, base.look, base.ask = __file__, lambda: None, self.ask
        base.running = self.made_up_server
        super().__init__(base, short)
        self.rate_of, self.late, self.busy_at, self.climbs = rate_of, late, busy_at, climbs
        self.started, self.asked, self.pieces, self.quick = [], [], 0, []

    @contextlib.contextmanager
    def made_up_server(self, name):
        its = self.base.given[name]
        words = (*its['arguments'], *(each for each in its['environment'] if each != DELAY))
        self.started.append(words)
        self.quick.append(its['environment'].get(DELAY))
        self.pieces = 0
        yield types.SimpleNamespace(words=words)

    def ask(self, name, shop, way, said, *options):
        said.write('load: something\n')
        options = dict(zip(options[::2], options[1::2], strict=True))
        start = self.started.count(shop.words) - 1
        rate, ns = self.rate_of(shop.words, start), self.late(shop.words, start)
        if rate is None:
            return 1
        if os.path.basename(options['--result']).startswith('warming-'):
            self.pieces += 1
            rate = rate[0] if isinstance(rate, list) else rate
            # The results here are of 10 s, and a piece has 8.
            rate = round(rate * 0.8 * (1.05 ** self.pieces if (shop.words, start) in self.climbs
                                       else 1))
        else:
            self.asked.append((shop.words, options))
        if '--rate' in options:
            rate = int(options['--rate'])
        rates = rate if isinstance(rate, list) else [rate] * int(options.get('--runs', 1))
        its = compare_test.result(rates, ns, seconds=10)
        its['loads'][0]['doubts'] = ['the server stood in line']  # its threads for each other
        if (shop.words, start) in self.busy_at and '--rate' not in options:
            its['loads'][0]['doubts'] += ['the tool stood in line']
        suite.keep_json(options['--result'], its)
        return 0


def by_table(table, otherwise=1000):
    return lambda words, start: table.get(words, otherwise)


def of_counts(rates):
    """By the number of connections alone."""
    return lambda words, start: rates.get(int(words[1]), 1000)


def counts(started):
    return [int(words[1]) for words in started]


class Test(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix='connections-test-')
        self.addCleanup(folder.cleanup)
        self.folder = os.path.join(folder.name, 'sweep')
        self.addCleanup(setattr, connections.readable, 'read', connections.readable.read)
        connections.readable.read = suite.read_json  # what is made up lacks the pieces of a run
        self.addCleanup(setattr, suite, 'wait_for_quiet', suite.wait_for_quiet)
        suite.wait_for_quiet = lambda patience: ''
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

    def tried(self, rates, **options):
        """How many connections it tried in step 1, in which order."""
        self.folder += '-more'
        self.run_it(of_counts(rates), servers=('vtr',), **options)
        return counts(self.sweep.started[:-4])

    def test_each_number_gets_a_start_and_the_best_two_take_turns_at_the_end(self):
        rates = {4: 1700, 8: 1800, 16: 1960, 32: 2000, 64: 1950, 100: 1940}
        well, chosen, _ = self.run_it(of_counts(rates), servers=('vtr',))
        self.assertTrue(well)
        self.assertEqual(chosen, {'vtr': {'arguments': ['--connections', '32'],
                                          'environment': {}, 'note': ''}})
        self.assertEqual(counts(self.sweep.started), [4, 8, 16, 32, 64, 100, 32, 16, 16, 32])
        full, calm = self.sweep.asked[-2][1], self.sweep.asked[-1][1]
        self.assertEqual((full['--runs'], calm['--rate']), ('2', '1000'))

    def test_more_are_not_tried_after_two_in_a_row_far_behind(self):
        self.assertEqual(self.tried({4: 1800, 8: 2000, 16: 1699, 32: 1699, 64: 3000}),
                         [4, 8, 16, 32])
        self.assertEqual(self.tried({4: 1800, 8: 2000, 16: 1699, 32: 1700, 64: 1699, 100: 3000}),
                         [4, 8, 16, 32, 64, 100])

    def test_still_fewer_are_tried_when_the_fewest_are_the_best(self):
        best = dict.fromkeys((8, 16, 32, 64, 100), 1900) | {4: 2000}
        few = [4, 8, 16, 32, 64, 100]
        self.assertEqual(self.tried(best), [*few, 2, 3])
        self.assertEqual(self.tried({**best, 2: 1900, 3: 2100}), [*few, 2, 3])
        self.assertEqual(self.tried({**best, 2: 2100, 3: 2050}), [*few, 2, 3, 1])
        self.assertEqual(self.tried({**best, 8: 2001}), few)
        # Its server has one for each of its processors.
        self.assertEqual(self.tried({**best, 2: 2100}, division='2/2/4'), [*few, 2, 3])

    def test_the_runs_at_the_end_decide_and_not_the_luck_before(self):
        lucky, steady = connections.most(4), connections.most(8)
        _, chosen, _ = self.run_it(
            lambda words, start: {lucky: (9000, [900, 3000], [900, 900]),
                                  steady: [2100] * 3}.get(words, [1000] * 3)[start],
            servers=('vtr',))
        self.assertEqual(chosen['vtr']['arguments'], list(steady))

    def test_tokio_tries_the_other_share_of_lent_ones_with_its_best_two_numbers(self):
        most = connections.most
        rates = by_table({most(16, 4): 2000, most(8, 2): 1900, most(16, 8): 2100}, 1800)
        _, chosen, _ = self.run_it(rates)
        self.assertEqual(self.sweep.started[:6], [most(4, 1), most(8, 2), most(16, 4),
                                                  most(32, 8), most(64, 16), most(100, 25)])
        self.assertEqual(self.sweep.started[6:8], [most(16, 8), most(8, 4)])
        self.assertEqual(chosen['tokio']['arguments'], list(most(16, 8)))
        # With 2 or 3 connections either share is one.
        self.folder += '-more'
        _, _, said = self.run_it(by_table({most(4, 1): 2000, most(3, 1): 2200, most(2, 1): 2100}))
        self.assertEqual(self.sweep.started[3:-6], [most(2, 1), most(3, 1)])
        # Each start is told once: one line a start, five in step 1.
        self.assertEqual(said.count('   after 32 s'), 5, said)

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

    def test_net_compiles_without_a_delay_only_while_the_best_two_are_looked_for(self):
        _, chosen, _ = self.run_it(by_table({}), servers=('aspnet', 'vtr'))
        first = len(connections.COUNTS['aspnet']) + 2
        self.assertEqual(self.sweep.quick[:first + 4], ['0'] * first + [None] * 4)
        self.assertEqual(set(self.sweep.quick[first + 4:]), {None})
        self.assertEqual(chosen['aspnet']['environment'], {})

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
                    'At 1,000 requests a second, about half of what it can do, its P99 is 2.00 ms '
                    'with these settings and 1.20 ms with --connections 32, which answers fewer '
                    'requests a second at full load.'))
                self.assertEqual('which answers fewer' in said, noted)

    def test_a_server_that_failed_has_no_settings_and_the_next_one_has(self):
        fails = connections.most(100, 25)
        well, chosen, said = self.run_it(
            lambda words, _: None if words == fails else 1000, servers=('tokio', 'vtr'))
        self.assertFalse(well)
        self.assertEqual(list(chosen), ['vtr'])
        self.assertIn('tokio has no settings: tokio with --connections 100 --lent 25: while it '
                      'warmed up by HTTP/1.1, there was no result: load: something', said)

    def test_a_server_that_still_became_faster_is_told(self):
        climbs = connections.most(100)
        _, _, said = self.run_it(by_table({}), servers=('vtr',), climbs=[(climbs, 0)])
        self.assertEqual(said.count('still getting faster'), 1)
        self.assertIn('vtr with --connections 100 was still getting faster after 240 s\n', said)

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
        self.assertIn('THE COMPUTER WAS BUSY in 2 of 10 starts', said)
        well, again, said = self.run_it(rates, servers=('vtr',))
        self.assertTrue(well)
        self.assertNotIn('BUSY', said)
        self.assertEqual(self.sweep.started, [other, fast])
        self.assertEqual(first, again)

    def test_a_folder_of_another_division_is_refused(self):
        self.run_it(by_table({}))
        with self.assertRaisesRegex(suite.Cannot, 'take a new folder'):
            self.run_it(by_table({}), division='2/2/4')

    def test_a_try_has_the_fewest_and_the_most_and_one_start_at_the_end(self):
        self.run_it(of_counts({4: 2000}), servers=('vtr',), short=True)
        self.assertEqual(counts(self.sweep.started), [4, 100, 4, 100])
        self.assertEqual([self.sweep.possible('vtr', those) for those in ((), (7,), (7, 9))],
                         [[], [7], [7, 9]])

    def test_a_try_has_short_loads_and_a_busy_computer_is_no_fault_of_it(self):
        whole = self.folder
        for short, times in ((False, {('3', '6')}), (True, {('0', '1')})):
            self.folder = os.path.join(whole, str(short))
            well, _, said = self.run_it(by_table({}), short=short,
                                        busy_at=[(connections.most(4, 1), 0)])
            self.assertEqual({(options['--warm-up'], options['--seconds'])
                              for _, options in self.sweep.asked}, times)
            self.assertEqual((well, 'A TRIAL' in said), (short, short))
        self.assertIsInstance(connections.asked_for([self.folder, '--try']).base, suite.Trial)
        self.assertNotIsInstance(connections.asked_for([self.folder]).base, suite.Trial)

    def test_all_three_servers_take_less_than_three_quarters_of_an_hour(self):
        for division in ('1/2/4', '2/2/4'):
            sweep = MadeUp(self.folder, None, division=division, servers=tuple(suite.SERVERS))
            self.assertLess(sweep.minutes(), 45)


if __name__ == '__main__':
    unittest.main()
