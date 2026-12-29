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


class MadeUp(connections.Sweep):
    """`rate_of` is a function of (server, its words, turn)."""

    def __init__(self, folder, rate_of, division='1/2/4', servers=('tokio',)):
        base = suite.Suite(folder, suite.Division(division, list(range(0, 16, 2))), list(servers),
                           ['http1'], 1, {name: __file__ for name in suite.SERVERS}, [])
        base.load, base.look, base.ask = __file__, lambda: None, self.ask
        base.running = self.running
        super().__init__(base, 2)
        self.rate_of, self.tried = rate_of, []

    @contextlib.contextmanager
    def running(self, name):
        its = self.base.given[name]
        yield types.SimpleNamespace(words=(*its['arguments'], *its['environment']))

    def ask(self, name, shop, way, said, *options):
        said.write('load: something\n')
        turn = len([one for one in self.tried if one == (name, shop.words)])
        self.tried.append((name, shop.words))
        if (rate := self.rate_of(name, shop.words, turn)) is None:
            return 1
        its = compare_test.result(10, 1_000_000, seconds=connections.SECONDS)
        runs = its['loads'][0]['runs']
        del runs[1:]
        runs[0]['done_in_time'] = rate * connections.SECONDS
        suite.keep_json(options[options.index('--result') + 1], its)
        return 0


def by_table(table, otherwise=1000):
    return lambda name, words, turn: table.get(words, otherwise)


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
            return well, json.load(f), said.getvalue()

    def test_the_fastest_setting_is_taken_and_the_second_round_goes_the_other_way(self):
        fast = connections.most(16, 4)
        well, chosen, _ = self.run_it(by_table({fast: 2000}), division='2/2/4')
        self.assertTrue(well)
        self.assertEqual(chosen, {'tokio': {'arguments': list(fast), 'environment': {}}})
        settings = [('tokio', each) for each in connections.SETTINGS['tokio']]
        self.assertEqual(self.sweep.tried, settings + settings[::-1])

    def test_all_rounds_count_and_not_the_fastest_one(self):
        lucky, steady = connections.most(4, 1), connections.most(32, 8)

        def rate(_, words, turn):
            return {lucky: (3000, 900), steady: (2100, 2100)}.get(words, (1000, 1000))[turn]
        _, chosen, _ = self.run_it(rate, division='2/2/4')
        self.assertEqual(chosen['tokio']['arguments'], list(steady))

    def test_one_thread_is_tried_on_one_processor_and_taken_when_it_is_always_faster(self):
        fast = connections.most(8, 2)
        one = (*fast, '--current-thread')
        for rates, taken in (((2100, 2200), one), ((1900, 2500), fast)):
            with self.subTest(rates=rates):
                self.folder += '-more'
                _, chosen, _ = self.run_it(
                    lambda _, words, turn, rates=rates: rates[turn] if words == one else
                    2000 if words == fast else 1000)
                self.assertEqual(self.sweep.tried[-2:], [('tokio', one)] * 2)
                self.assertEqual(chosen['tokio']['arguments'], list(taken))

    def test_the_collector_with_all_its_heaps_is_tried_on_more_processors(self):
        fast = connections.most(64)
        name = 'DOTNET_GCDynamicAdaptationMode'
        rates = by_table({fast: 2000, (*fast, name): 2500})
        _, chosen, _ = self.run_it(rates, division='2/2/4', servers=('aspnet',))
        self.assertEqual(chosen, {'aspnet': {'arguments': list(fast), 'environment': {name: '0'}}})
        self.folder += '-more'
        self.run_it(rates, servers=('aspnet',))
        self.assertNotIn(('aspnet', (*fast, name)), self.sweep.tried)

    def test_a_server_that_failed_has_no_settings_and_the_next_one_has(self):
        fails = connections.most(100, 25)
        well, chosen, said = self.run_it(
            lambda name, words, _: None if words == fails else 1000, servers=('tokio', 'vtr'))
        self.assertFalse(well)
        self.assertEqual(list(chosen), ['vtr'])
        self.assertIn('tokio has no settings: tokio with --connections 100 --lent 25: there was no'
                      ' result: load: something', said)

    def test_what_is_there_is_not_measured_again(self):
        first = self.run_it(by_table({connections.most(8, 4): 2000}))
        again = self.run_it(by_table({}, otherwise=None))
        self.assertEqual(self.sweep.tried, [])
        self.assertEqual(first[1], again[1])

    def test_a_folder_of_another_division_is_refused(self):
        self.run_it(by_table({}))
        with self.assertRaisesRegex(suite.Cannot, 'take a new folder'):
            self.run_it(by_table({}), division='2/2/4')


if __name__ == '__main__':
    unittest.main()
