#!/usr/bin/env python3
"""However a run of the suite ends, nothing that it started is left, and all of it ran on the
processors that it was given: ../../suite_ends.py's look at the real suite, whose databases, server
and load tool are made up (little_suite.py). Real ones, and Windows, are for that program itself.

Usage: suite_ends_test.py
"""
import os
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, '../..')]
import little_suite  # noqa: E402
import suite  # noqa: E402
import suite_ends  # noqa: E402

PATIENCE = 5  # seconds


class Test(unittest.TestCase):
    def setUp(self):
        self.given = suite.one_of_each_core(os.sched_getaffinity(0))[:4]
        if len(self.given) < 4:
            self.skipTest('the suite takes 4 cores')
        folder = tempfile.TemporaryDirectory(prefix='suite-ends-test-')
        self.addCleanup(folder.cleanup)
        self.folder = folder.name
        self.addCleanup(setattr, suite_ends, 'START', suite_ends.START)
        suite_ends.START = 20  # a mutant that comes to nothing is a failure in time

    def words(self, stage):
        return {'words': [sys.executable, os.path.join(HERE, 'little_suite.py'), stage,
                          self.folder],
                'given': set(self.given), 'programs': little_suite.programs(self.folder)}

    def cell(self, stage, how, reached='load'):
        wrong, _ = suite_ends.try_cell(reached, how, PATIENCE, **self.words(stage))
        self.assertEqual(wrong, '')

    def test_ctrl_c_during_a_load(self):
        self.cell('load', 'ctrl-c')

    def test_a_closed_terminal_during_a_load(self):
        self.cell('load', 'close')

    def test_a_signal_to_end_during_a_load(self):
        self.cell('load', 'term')

    def test_the_suite_killed_during_a_load(self):
        self.cell('load', 'kill')

    def test_the_load_tool_killed(self):
        self.cell('load', 'kill-load')

    def test_the_server_killed(self):
        self.cell('asks', 'kill-server')

    def test_a_run_that_comes_to_its_end(self):
        self.cell('end', 'end')

    def test_ctrl_c_while_the_contract_is_asked_for(self):
        self.cell('contract', 'ctrl-c', 'contract')

    def test_the_suite_killed_while_the_contract_is_asked_for(self):
        self.cell('contract', 'kill', 'contract')

    def test_the_program_killed_that_runs_the_suite(self):
        self.cell('all', 'kill')

    def test_ctrl_c_in_the_program_that_runs_the_suite(self):
        self.cell('all', 'ctrl-c')

    def test_the_check_of_every_cell_killed(self):
        """Its parts print into files, so nothing is on the screen to compare."""
        with mock.patch.object(suite_ends.Run, 'misplaced', lambda _: ''):
            self.cell('parts', 'kill')

    def test_the_trace_killed_during_its_load(self):
        its = suite_ends.Run(**self.words('trace'))
        self.addCleanup(its.close)
        its.wait_for(lambda: its.called(its.programs['load']), 'the load tool')
        its.end('kill')
        self.assertEqual(its.left(PATIENCE)[0], [])

    def test_what_is_left_is_told(self):
        """The look itself: a program that nobody ends with the suite, and one that has left the
        session and has no mark any more."""
        code = ("import subprocess, time; subprocess.Popen(['sleep', '31'], env={}, "
                "start_new_session=True); subprocess.Popen(['sleep', '32']); time.sleep(33)")
        its = suite_ends.Run([sys.executable, '-c', code], set(self.given), {})
        self.addCleanup(its.close)
        for name in ('sleep 31', 'sleep 32'):
            its.wait_for(lambda name=name: its.called(name), name)
        its.end('kill')
        self.assertEqual(its.left(0.5)[0], ['sleep 31 ', 'sleep 32 '])
        its.close()
        self.assertEqual(its.there(), {})

    def test_a_program_in_the_wrong_place_is_told(self):
        self.assertEqual(suite_ends.outside({'a': {0}, 'b': {0, 3}, 'c': {5}}, {0, 1}), ['b', 'c'])
        self.assertEqual(suite_ends.not_apart({'server': {0}, 'load': {1}, 'databases': {2}}), '')
        self.assertEqual(suite_ends.not_apart({'server': {0, 1}, 'load': {1}, 'databases': {2}}),
                         'load and server share processors')

    def test_databases_in_a_machine_of_their_own_are_not_looked_for_here(self):
        screen = ('Processors: the server on 0,2, the load tool on 4, left for the machine of the '
                  'databases: 6. A server on 2 of them says nothing of one on more.')
        places = {'server': {0, 2}, 'load': {4}}
        for note, wrong in (('/a/place.json', ''), ('', 'not found: databases')):
            with mock.patch.dict(os.environ, {suite_ends.NOTE: note}):
                its = suite_ends.Run([sys.executable, '-c', 'import time; time.sleep(20)'],
                                     set(self.given), {})
                self.addCleanup(its.close)
                its.screen = lambda: screen
                self.assertEqual(its.wrong_with({}, places), wrong)
        with mock.patch.dict(os.environ, {suite_ends.NOTE: '/a/place.json'}):
            its = suite_ends.Run([sys.executable, '-c', 'import time; time.sleep(20)'],
                                 set(self.given), {})
        self.addCleanup(its.close)
        its.screen = lambda: screen
        self.assertIn('it printed [{0, 2}, {4}] first', its.wrong_with(
            {}, {'server': {0, 6}, 'load': {4}}))

    def test_the_suite_that_is_told_which_server_to_start_is_not_that_server(self):
        """It would be ended for the server, and be found on the load tool's processors."""
        code = "import subprocess, time; subprocess.Popen(['sleep', '31']); time.sleep(33)"
        its = suite_ends.Run([sys.executable, '-c', code, '--program', 'tokio=sleep'],
                             set(self.given), {})
        self.addCleanup(its.close)
        its.wait_for(lambda: 'sleep 31 ' in its.there().values(), 'the server')
        self.assertEqual([its.there()[number] for number in its.called('sleep')], ['sleep 31 '])
        self.assertTrue(suite_ends.runs('/a/shop --listen 1', '/a/shop'))
        self.assertFalse(suite_ends.runs('suite.py --program tokio=/a/shop', '/a/shop'))

    def test_a_program_of_windows_that_ends_while_it_is_asked_is_left_out(self):
        self.assertEqual(suite_ends.those_that_run(
            '12 85 C:\\a b\\shop.exe\r\n\r\n13  C:\\Program Files\\x.exe\r\n14 5 \r\n'
            '15 1 C:\\load.exe\r\n'), {12: (85, 'C:\\a b\\shop.exe'), 15: (1, 'C:\\load.exe')})

    def test_a_shell_with_too_few_processors_is_told_so_at_the_start(self):
        done = subprocess.run(
            [*self.words('load')['words']], capture_output=True, text=True, check=False,
            preexec_fn=lambda: os.sched_setaffinity(0, self.given[:3]))
        self.assertEqual(done.returncode, 2)
        self.assertIn('this shell may use 3 cores, and it takes 4', done.stderr)


if __name__ == '__main__':
    unittest.main()
