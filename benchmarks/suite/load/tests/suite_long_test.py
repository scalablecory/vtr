#!/usr/bin/env python3
"""../../suite_long.py with servers that are made up here: which of them runs a second time, and
what the page says of a doubt that came once or twice. No server, no database and no load tool runs.

Usage: suite_long_test.py
"""
import os
import subprocess
import sys
import tempfile
import time
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import compare_test  # noqa: E402
import consumed  # noqa: E402
import suite  # noqa: E402
import suite_long  # noqa: E402
import suite_test  # noqa: E402

SLOWER = 'the answers became slower: run 1'
MEMORY = "the server's memory still grew: run 1"
BUSY = 'the computer was busy: run 1'


TABLES = [[0, 100, 300, 200_000], [600, 200, 402, 200_500], [1200, 300, 504, 201_000]]


def disk(tables=None, files=0, wrote=1000, why=''):
    """What consumed.Watch says of a run whose programs' files grew by so many bytes."""
    return {'why': why, 'written': [0, wrote],
            'tables': [[at, own * 10**6, every * 10**6, last] for at, own, every, last in
                       tables or TABLES],
            'looks': [{'at': at, 'free': {'a disk': 50 * 10**9 - at}, consumed.CLUSTER: 0,
                       consumed.LOG: 10**9, consumed.RUN: 5000 + files * at // 1200}
                      for at in (0, 600, 1200)]}


class MadeUpLong(suite_test.MadeUp, suite_long.Long):
    """`doubts` has those of (server, run), and `ends` the runs in which the server ended. `faults`
    are functions that change a run's numbers, or what disk() says of it, by (server, run)."""

    def __init__(self, folder, doubts=None, ends=(), seconds=1200, faults=None, disks=None):
        self.doubts, self.ends = doubts or {}, ends
        self.faults, self.disks = faults or {}, disks or {}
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
             'server_memory': memory, 'server_files': files, 'databases_memory': 400_000_000}
            for memory, files in ((50_000_000, 70), (64_000_000, 71))]
        if (name, turn + 1) in self.ends:
            load.update(ended='it was gone after 300 s', runs=[], failed=True)
        if change := self.faults.get((name, turn + 1)):
            change(load, load['runs'][0])

    def watch_of(self, shop):
        its = self.disks.get((self.made[-1], self.made.count(self.made[-1])), disk())
        return types.SimpleNamespace(start=lambda seconds: None, stop=lambda: its)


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
        self.assertRegex(page, r'\n  Tokio, run 1 +3[78],\d+ +.*50\.0 MB to 64\.0 MB +70 to 71 +'
                               r'400 MB to 400 MB\n')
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
                      'whether it became slower or stood still.\n', page)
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

        with open(os.path.join(HERE, '../report.cpp'), encoding='utf-8') as f:
            source = f.read()
        for noted in suite_long.NOTED:
            self.assertRegex(source, r'(out\.push_back\(|tool_stood_still = )"' + noted)

    def test_a_time_that_is_the_load_tools_own_is_an_upper_limit(self):
        def mostly_its_own(_load, run):
            run['tool_late'] = compare_test.times(run['latency']['up_to_ns'][0] * 6 // 10, 1)
        page, good = self.run_it(MadeUpLong(self.folder, faults={('tokio', 1): mostly_its_own}))
        self.assertTrue(good)
        self.assertRegex(page, r'\n  Tokio, run 1 +\S+ +< \S+ \S+ +< \S+ \S+ +[^<]*\n')
        self.assertRegex(page, r'\n  vtr, run 1 [^<]*\n')
        self.assertIn('\n' + suite_long.compare.LIMIT + '\n', page)

    def twice(self, faults=None, disks=None, doubts=None):
        """What the page says of Tokio when both of its runs had this, and of vtr whose first one
        had it."""
        runs = ('tokio', 1), ('tokio', 2), ('vtr', 1)
        folder = tempfile.mkdtemp(dir=self.temporary.name)
        page, good = self.run_it(MadeUpLong(folder, doubts and dict.fromkeys(runs, doubts),
                                            faults=faults and dict.fromkeys(runs, faults),
                                            disks=disks and dict.fromkeys(runs, disks)))
        self.assertFalse(good)
        self.assertIn('ASP.NET Core: nothing was found against it.\n', page)
        return page

    def is_clean(self, page):
        """Of a page that has a doubt in one of two runs, `good` is true as well."""
        self.assertEqual(page.count(': nothing was found against it.\n'), 3)

    def is_doubted(self, doubt, **what):
        page = self.twice(**what)
        self.assertIn('\nTokio: %s, IN BOTH RUNS.' % doubt, page)
        self.assertIn('vtr: %s, once in two runs: the other one did not show it.\n' % doubt, page)

    def test_a_wrong_answer_is_a_failure(self):
        page = self.twice(lambda load, run: run.update(went_wrong=1))
        self.assertRegex(page, r'\nTokio: it FAILED: .*, IN BOTH RUNS\.')
        self.assertRegex(page, r'vtr: it FAILED: .*, once in two runs')

    def test_a_server_that_was_started_again_is_told(self):
        for faults in (lambda _, run: run.update(server_share=None),
                       lambda _, run: run['course'][1].update(server_memory=None)):
            self.is_doubted(suite_long.LOST, faults=faults)

    def test_one_answer_that_came_late_is_told(self):
        def late(ns):
            def change(_, run):
                its = run['latency']
                its.update(up_to_ns=[1_000_000, 4_000_000_000], counts=[its['counts'][0] - 1, 1],
                           most_ns=ns)
            return change
        self.is_doubted('answers came after more than a second', faults=late(1_000_000_001))
        page, _ = self.run_it(MadeUpLong(self.folder, faults={('vtr', 1): late(1_000_000_000)}))
        self.is_clean(page)

    def test_a_stop_while_others_had_the_processors_is_nobodys(self):
        stood = 'hardly an answer from 3 to 6 s'
        page, good = self.run_it(MadeUpLong(self.folder, {
            ('vtr', 1): [stood, 'the server stood in line'], ('vtr', 2): [stood],
            ('tokio', 1): [stood, 'the tool stood in line'],
            ('tokio', 2): [stood, 'the tool stood in line'],
            ('aspnet', 1): [MEMORY, 'the tool stood in line'], ('aspnet', 2): [MEMORY]}))
        self.assertFalse(good)
        self.assertIn('vtr: hardly an answer once, and in the other run the computer was busy: '
                      'that does not tell whose it is.\n', page)
        self.assertIn('Tokio: other programs had its processors in both runs', page)
        self.assertIn("ASP.NET Core: the server's memory still grew, IN BOTH RUNS.", page)

    def test_the_memory_of_the_databases_is_the_servers_too(self):
        def grew(by):
            def change(_, run):
                first, last = run['course']
                run['course'] = [{**first, 'databases_memory': 100_000_000}, {**first, 'done': 0},
                                 {**last, 'databases_memory': 400_000_000 + by}]
            return change
        self.is_doubted("the databases' memory still grew", faults=grew(300_000_001))
        page, _ = self.run_it(MadeUpLong(self.folder, faults={('vtr', 1): grew(300_000_000)}))
        self.is_clean(page)
        self.assertRegex(page, r'\n  vtr, run 1 .* 71   100 MB to 700 MB\n')

    def test_a_disk_without_room_for_the_longest_run_is_refused_before_it(self):
        made = MadeUpLong(self.folder)
        # 3 GB are left, 5 GB fixed, 3,870,000 sessions, and 3,600,000 orders of 280 bytes.
        self.assertAlmostEqual(made.room() / 1e9, 9.6, delta=0.01)
        room = types.SimpleNamespace(free=made.room())
        with (mock.patch('shutil.disk_usage', lambda _: room),
              mock.patch('suite.Suite.look'),
              mock.patch('suite.database.folder', lambda: self.temporary.name)):
            suite_long.Long.look(made)
            room.free -= 1
            with self.assertRaisesRegex(suite.Cannot, 'can take 6.60 GB of the disk and has to '
                                                      'leave 3.00 GB, and .* has 9.60 GB'):
                suite_long.Long.look(made)

    def test_a_doubt_that_this_program_does_not_know_is_one(self):
        self.is_doubted('requests: unanswered', doubts=['1,200 unanswered'])
        self.is_doubted('the server broke a rule', doubts=['the server broke a rule'])

    def test_what_the_load_tool_says_of_itself_is_told_and_is_no_doubt(self):
        page, good = self.run_it(made := MadeUpLong(self.folder, {
            ('vtr', 1): ['the tool was busy', 'a thread of the server was full']}))
        self.assertTrue(good)
        self.assertEqual(len(made.made), 3)
        self.assertIn('\nvtr, run 1, which says nothing against the server: the tool was busy; a '
                      'thread of the server was full.\n', page)

    def test_files_that_grow_are_told(self):
        self.is_doubted("the programs' own files grew", disks=disk(files=5_000_001))
        self.is_doubted('the server wrote files', disks=disk(wrote=5_000_001))
        self.is_doubted('tables grew whose rows stay as many', disks=disk(
            [[0, 100, 300, 0], [600, 200, 402, 0], [1200, 300, 553, 0]]))
        page, _ = self.run_it(MadeUpLong(self.folder, disks={
            ('vtr', 1): disk(files=5_000_000, wrote=5_000_000),
            ('tokio', 1): disk([[0, 100, 300, 0], [600, 200, 402, 0], [1200, 300, 552, 0]]),
            ('aspnet', 1): disk(wrote=None)}))
        self.is_clean(page)
        self.assertIn('; the server itself wrote what nobody saw. Free: ', page)

    def test_the_page_says_what_a_run_took_of_the_disks(self):
        page, _ = self.run_it(MadeUpLong(self.folder))
        self.assertIn(
            "\nTokio, run 1: in 1200 s the tables grew by 204 MB, 200000 bytes for each of 1,000 "
            "orders; PostgreSQL's log of changes took 1.00 GB of the disk at most, and the files "
            'of the programs grew by 0.00 KB; the server itself wrote 1.00 KB. Free: a disk '
            '50.0 GB, before that 50.0 GB.\n', page)

    def test_a_disk_that_is_nearly_full_ends_the_run(self):
        why = "the run was ended, since Windows' disk had less than 3 GB of room left"
        page, good = self.run_it(MadeUpLong(self.folder, disks={('vtr', 1): disk(why=why)}))
        self.assertFalse(good)
        self.assertIn('vtr: it FAILED: %s, once in two runs' % why, page)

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

    def test_a_server_that_answered_nothing_in_time_has_failed_and_has_no_rate_of_0(self):
        def late(_, run):
            run.update(done_in_time=0, rest_seconds=2.0,
                       course=[{**piece, 'done': 0} for piece in run['course']])
        page, good = self.run_it(MadeUpTrial(self.folder, faults={('tokio', 1): late}, seconds=60))
        self.assertFalse(good)
        self.assertIn('\nTokio: it FAILED: it answered nothing by HTTPS in 60 s; its last answers '
                      'came 2.0 s after the end\n', page)
        self.assertRegex(page, r'\n  Tokio, run 1 +none in time ')


class WatchTest(unittest.TestCase):
    """consumed.Watch on real files, with tables that are made up."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='suite-long-')
        self.addCleanup(temporary.cleanup)
        self.folder = temporary.name
        os.mkdir(os.path.join(self.folder, 'pg_wal'))
        self.tables, self.ended = [[1, 10, 1], [2, 11, 2], [3, 12, 3]], []

    def write(self, name, size):
        with open(os.path.join(self.folder, name), 'wb') as f:
            f.write(b'x' * size)

    def watch(self, written=lambda: 0):
        its = object.__new__(suite.database.Databases)
        its.cluster, its.sockets = self.folder, self.folder
        return consumed.Watch(
            its.takes, {'a disk': self.folder}, lambda: self.tables.pop(0), written,
            lambda: self.ended.append(1), every=0.01)

    def test_databases_whose_machine_is_gone_do_not_hide_the_run(self):
        its, said = self.watch(), [[5, 6, 7]]
        its.takes, its.every = lambda: said.pop(0), 1000  # the thread looks at nothing meanwhile
        its.start(1000)
        its.look()
        kept = its.stop()
        self.assertEqual([[look[place] for place in consumed.PLACES] for look in kept['looks']],
                         [[5, 6, 7]] * 3)
        its.looks.clear()
        with self.assertRaises(IndexError):  # they never said anything
            its.look()

    def test_a_machine_of_the_databases_has_its_own_disk(self):
        """What lies here from a run without one is not looked at."""
        long = types.SimpleNamespace(folder=self.folder, on_windows=False)
        shop = types.SimpleNamespace(data=types.SimpleNamespace(
            cluster='/nowhere/shop', takes=lambda: [5, 6, 7]), server=mock.Mock())
        with mock.patch.object(suite.place, 'of', lambda: 'a machine'):
            its = suite_long.Long.watch_of(long, shop)
        self.assertEqual(its.takes(), [5, 6, 7])
        self.assertEqual(its.disks['the disk of FOLDER'], self.folder)
        self.assertNotIn("the databases' disk", its.disks)
        shop.data.cluster = self.folder
        with mock.patch.object(suite.place, 'of', lambda: None):
            its = suite_long.Long.watch_of(long, shop)
        self.assertEqual(its.disks["the databases' disk"], self.folder)
        self.assertNotIn('the disk of FOLDER', its.disks)

    def look_until(self, its, there):
        end = time.monotonic() + 10
        while not there():
            self.assertLess(time.monotonic(), end)
            time.sleep(0.01)
        return its.stop()

    def test_it_sees_what_grows_and_asks_the_tables_three_times(self):
        its = self.watch(written=iter((5, 25)).__next__)
        its.start(0.1)
        self.write('table', 1_000_000)
        self.write('pg_wal/changes', 300_000)
        kept = self.look_until(its, lambda: len(its.counted) == 2)
        self.assertAlmostEqual(consumed.grown(kept, consumed.CLUSTER), 1_000_000, delta=20_000)
        self.assertAlmostEqual(consumed.grown(kept, consumed.LOG), 300_000, delta=20_000)
        self.assertEqual([its[1:] for its in kept['tables']], [[1, 10, 1], [2, 11, 2], [3, 12, 3]])
        self.assertGreaterEqual(kept['tables'][1][0], 0)
        self.assertEqual(consumed.written(kept), 20)
        self.assertEqual((kept['why'], self.ended), ('', []))

    def test_databases_that_have_ended_do_not_hide_the_run(self):
        self.tables = self.tables[:1]
        its = self.watch()
        its.start(1000)
        kept = its.stop()
        self.assertEqual(len(kept['tables']), 1)
        self.assertEqual(consumed.found_in(kept), [])

    def test_a_disk_without_room_ends_the_run_once(self):
        room = types.SimpleNamespace(free=consumed.LEAST_FREE)
        with mock.patch('shutil.disk_usage', lambda _: room):
            its = self.watch()
            its.start(1000)
            self.assertEqual(self.ended, [])
            room.free -= 1
            kept = self.look_until(its, lambda: len(its.looks) > 5 and self.ended)
        self.assertEqual(self.ended, [1])
        self.assertEqual(kept['why'], 'the run was ended, since a disk had less than 3 GB of room '
                                      'left')

    def test_what_a_process_writes_is_known(self):
        name = os.path.join(self.folder, 'its')
        with subprocess.Popen(
                [sys.executable, '-c', 'import sys\nsys.stdin.readline()\n'
                 'open(%r, "wb").write(b"x" * 3_000_000)\nprint("done", flush=True)\n'
                 'sys.stdin.readline()' % name], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                text=True) as child:
            before = consumed.written_by(child.pid)
            child.stdin.write('\n')
            child.stdin.flush()
            self.assertEqual(child.stdout.readline(), 'done\n')
            self.assertGreaterEqual(consumed.written_by(child.pid) - before, 3_000_000)
            child.stdin.close()
        self.assertIsNone(consumed.written_by(child.pid))


if __name__ == '__main__':
    unittest.main()
