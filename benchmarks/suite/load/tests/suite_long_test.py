#!/usr/bin/env python3
"""../../suite_long.py with servers that are made up here: which of them runs a second time, and
what the page says of a doubt that came once or twice. No server, no database and no load tool runs.

Usage: suite_long_test.py
"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import compare_test  # noqa: E402
import suite  # noqa: E402
import suite_long  # noqa: E402
import suite_test  # noqa: E402

SLOWER = 'the answers became slower: run 1'
MEMORY = "the server's memory still grew: run 1"
BUSY = 'the computer was busy: run 1'


class MadeUpLong(suite_test.MadeUp, suite_long.Long):
    """`doubts` has those of (server, run), and `ends` the runs in which the server ended."""

    def __init__(self, folder, doubts=None, ends=(), seconds=1200):
        self.doubts, self.ends = doubts or {}, ends
        suite_long.Long.__init__(
            self, 'https', seconds, folder=folder,
            division=suite.Division('1/2/4', list(range(0, 16, 2))),
            servers=['vtr', 'tokio', 'aspnet'],
            programs={name: __file__ for name in suite.SERVERS}, elsewhere=[])
        self.load = __file__
        self.does, self.rates = self.has, suite_test.RATES
        self.made, self.asked, self.by, self.now = [], [], [], 0
        self.dice = suite_test.random.Random(5)
        self.begin_warming()

    rates_of = suite_long.Long.rates_of

    def has(self, name, turn, _, its):
        load = its['loads'][0]
        load['doubts'] = self.doubts.get((name, turn + 1), [])
        load['runs'][0]['course'] = [
            {**compare_test.PIECE, 'done': load['runs'][0]['done_in_time'] // 2,
             'server_memory': memory, 'server_files': files}
            for memory, files in ((50_000_000, 70), (64_000_000, 71))]
        if (name, turn + 1) in self.ends:
            load.update(ended='it was gone after 300 s', runs=[], failed=True)


class MadeUpTrial(MadeUpLong, suite_long.LongTrial):
    pass


class LongTest(suite_test.InAFolder):
    def test_a_server_without_a_doubt_runs_once(self):
        page, good = self.run_it(made := MadeUpLong(self.folder))
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet'])
        self.assertEqual({seconds for _, _, _, seconds in made.asked}, {1200})
        self.assertTrue(good)
        self.assertTrue(page.startswith(
            'vtr: nothing was found against it.\nTokio: nothing was found against it.\n'), page)
        self.assertIn('\nNOT with their best settings: ', page)
        self.assertRegex(page, r'\n  Tokio, run 1 +3[78],\d+ +.*50\.0 MB to 64\.0 MB +70 to 71\n')
        self.assertIn('(`browse` by HTTPS at full load, 64 connections, 20 minutes of each run, ',
                      page)
        # The same command needs only the page.
        again = MadeUpLong(self.folder)
        again.look = lambda: self.fail('it looked, though all is there')
        self.run_it(again)
        self.assertEqual(again.made, [])

    def test_a_doubt_that_comes_again_is_the_servers(self):
        made = MadeUpLong(self.folder, {('tokio', 1): [SLOWER], ('tokio', 2): [SLOWER]})
        page, good = self.run_it(made)
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet', 'tokio'])
        self.assertFalse(good)
        self.assertIn('\nTokio: the answers became slower, IN BOTH RUNS.\n', page)
        self.assertIn('\n  Tokio, run 2 ', page)
        self.assertNotIn('vtr, run 2', page)

    def test_a_doubt_that_does_not_come_again_is_none(self):
        page, good = self.run_it(MadeUpLong(self.folder, {('vtr', 1): [SLOWER]}))
        self.assertTrue(good)
        self.assertIn('vtr: the answers became slower, once in two runs: the other one did not '
                      'show it.\n', page)

    def test_memory_that_grows_twice_can_also_be_pools(self):
        page, good = self.run_it(MadeUpLong(self.folder, {('aspnet', 1): [MEMORY],
                                                          ('aspnet', 2): [MEMORY, SLOWER]}))
        self.assertFalse(good)
        self.assertIn("ASP.NET Core: the server's memory still grew, IN BOTH RUNS. That can also "
                      'be a server that fills its pools: a longer run tells.\n'
                      'ASP.NET Core: the answers became slower, once in two runs', page)

    def test_a_busy_computer_settles_nothing(self):
        page, good = self.run_it(made := MadeUpLong(self.folder, {
            ('tokio', 1): [BUSY], ('tokio', 2): [BUSY],
            ('vtr', 1): [BUSY], ('aspnet', 1): [SLOWER], ('aspnet', 2): [BUSY]}))
        self.assertEqual(made.made[3:], ['aspnet', 'tokio', 'vtr'])
        self.assertFalse(good)
        self.assertIn('Tokio: other programs had its processors in both runs, so nobody knows '
                      'whether it became slower.\n', page)
        self.assertIn('vtr: nothing was found against it.\n', page)  # the second run was quiet
        self.assertIn('ASP.NET Core: the answers became slower once, and in the other run the '
                      'computer was busy: that does not tell whose it is.\n', page)
        self.assertNotIn('IN BOTH RUNS', page)

    def test_a_server_that_ends_is_told_also_when_it_did_so_once(self):
        ends = [('vtr', 1), ('tokio', 1), ('tokio', 2)]
        page, good = self.run_it(MadeUpLong(self.folder, ends=ends))
        self.assertFalse(good)
        self.assertIn('vtr: it FAILED: it ended: it was gone after 300 s, once in two runs', page)
        self.assertIn('Tokio: it FAILED: it ended: it was gone after 300 s, IN BOTH RUNS.', page)
        self.assertRegex(page, r'\n  vtr, run 1 +it did not end\n')
        self.assertFalse(self.run_it(MadeUpLong(os.path.join(self.temporary.name, 'other'),
                                                ends=[('vtr', 1)]))[1])

    def test_a_run_that_is_not_there_yet_is_named(self):
        made = MadeUpLong(self.folder, {('tokio', 1): [SLOWER], ('tokio', 2): [SLOWER]})
        self.run_it(made)
        for name in ('tokio-02.json', 'aspnet-01.json'):
            os.remove(made.path(name))
        lines, good = suite_long.lines_of(made.kept(), 1200, 'https')
        self.assertFalse(good)
        self.assertIn('Tokio: the answers became slower, in its one run. It is not repeated yet, '
                      'so that may be chance: the same command goes on.', lines)
        self.assertIn('ASP.NET Core was not measured: the same command goes on.', lines)
        self.run_it(again := MadeUpLong(self.folder))
        self.assertEqual(again.made, ['aspnet', 'tokio'])
        os.remove(made.path('tokio-02.json'))
        self.run_it(again := MadeUpLong(self.folder))
        self.assertEqual(again.made, ['tokio'])

    def test_each_doubt_is_one_that_the_load_tool_has(self):
        with open(os.path.join(HERE, '../course.cpp'), encoding='utf-8') as f:
            source = f.read()
        for doubt in suite_long.DOUBTS:
            self.assertIn('"' + doubt, source)

    def test_there_are_sessions_enough_for_the_whole_run(self):
        # 60,000 requests a second, of which 1 in 20 takes a new one, and a minute and a half for
        # the warm-up.
        made = MadeUpLong(self.folder, seconds=1200)
        self.assertEqual(made.cold, 3_870_000)
        self.run_it(made)
        self.assertEqual(made.cold, 3_870_000)

    def test_the_page_says_when_a_server_still_became_faster_as_its_run_began(self):
        made = MadeUpLong(self.folder)
        made.course = lambda name, start, way, number: 5000 if name != 'aspnet' else round(
            2000 * 1.05 ** number)
        page, _ = self.run_it(made)
        self.assertEqual(page.count('STILL GETTING FASTER'), 1)
        self.assertIn('ASP.NET Core WAS STILL GETTING FASTER when its warm-up ended, after 240 s '
                      'of load, in 1 of 1 starts', page)
        self.assertIn('vtr 32 s, Tokio 32 s, ASP.NET Core 240 s.', page)

    def test_the_time_that_is_announced_has_the_warm_up_and_the_sessions(self):
        # 20 minutes, 2 of start and warm-up, and 2 for 3,870,000 sessions; two starts of each.
        self.assertAlmostEqual(MadeUpLong(self.folder).minutes(['vtr']), 47.9, delta=0.2)

    def test_a_run_without_a_course_is_refused(self):
        with self.assertRaisesRegex(suite.Cannot, '--seconds takes 20 or more'):
            suite_long.asked_for([self.folder, '--seconds', '19'])

    def test_a_trial_is_one_run_of_a_minute_whose_doubts_are_no_fault(self):
        for words, seconds in (([], 60), (['--seconds', '30'], 30)):
            its = suite_long.asked_for([self.folder, '--try', *words])
            self.assertEqual((type(its), its.seconds), (suite_long.LongTrial, seconds))
        self.assertEqual(suite_long.asked_for([self.folder]).seconds, 1200)
        made = MadeUpTrial(self.folder, {('vtr', 1): [SLOWER]}, seconds=60)
        page, good = self.run_it(made)
        self.assertTrue(good)
        self.assertEqual(made.made, ['vtr', 'tokio', 'aspnet'])
        self.assertEqual({options[3] for *_, options in made.pieces}, {'2'})
        self.assertTrue(page.startswith('A TRIAL (--try), '), page[:99])
        self.assertIn('\nvtr: it ran to the end. Of so short a run these mean nothing: the answers '
                      'became slower.\nTokio: it ran to the end.\n', page)
        self.assertNotIn('Each start began with full load', page)

    def test_a_trial_in_which_a_server_ended_has_failed(self):
        page, good = self.run_it(MadeUpTrial(self.folder, ends=[('tokio', 1)], seconds=60))
        self.assertFalse(good)
        self.assertIn('\nTokio: it FAILED: it ended: it was gone after 300 s\n', page)


if __name__ == '__main__':
    unittest.main()
