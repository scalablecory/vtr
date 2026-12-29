"""tools/test_jobs.py: the tests of one `check.py test` several at a time, those that must be
alone after them, and the record of their times. No ctest runs: a function stands for it.
Mutations: tools/tests/test_jobs_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import test_jobs  # noqa: E402

LATE = 'The following tests FAILED:\n\t  3 - %s (Timeout)\n'


def test(name, **props):
    return name, (['/x'], props)


class Run(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = d.name
        os.makedirs(os.path.join(self.dir, 'Testing/Temporary'))

    def record(self, text=None):
        path = Path(test_jobs.cost_file(self.dir))
        if text is not None:
            path.write_text(text)
        return path.read_text()

    def run_all(self, tests, most, run):
        """(status, [(test, its result) as told], output)."""
        told, out = [], io.StringIO()
        with contextlib.redirect_stdout(out):
            statuses = test_jobs.run_all(self.dir, tests, most, run, lambda t, ran: (
                told.append((t[0], ran[0])), int(ran[0] != 0))[1])
        self.assertEqual(len(statuses), len(told))
        return max(statuses), told, out.getvalue()

    def test_as_many_run_at_a_time_as_asked_and_no_more(self):
        lock, now, most = threading.Lock(), [0], [0]
        both = threading.Barrier(2, timeout=30)  # broken unless two run at a time
        third = threading.Event()

        def run(t):
            with lock:
                now[0] += 1
                most[0] = max(most[0], now[0])
                if now[0] > 2:
                    third.set()
            both.wait()
            if t[0] in ('t0', 't1'):
                third.wait(1)  # a third that may run has the time to begin, on a busy machine too
            with lock:
                now[0] -= 1
            return 0, '', 1.0
        status, told, _ = self.run_all([test('t%d' % i) for i in range(6)], 2, run)
        self.assertEqual((status, len(told), most[0]), (0, 6, 2))

    def test_the_lines_come_in_the_order_asked_for_and_a_failure_counts(self):
        second = threading.Event()

        def run(t):
            if t[0] == 'a':
                self.assertTrue(second.wait(30))
            second.set()
            return int(t[0] == 'b'), '', 1.0
        self.assertEqual(self.run_all([test('a'), test('b'), test('c')], 2, run)[:2],
                         (1, [('a', 0), ('b', 1), ('c', 0)]))

    def test_a_lock_a_fixture_and_quiet_run_alone_after_the_others(self):
        running, beside = set(), {}

        def run(t):
            running.add(t[0])
            time.sleep(0.02)
            beside[t[0]] = len(running)
            running.discard(t[0])
            return 0, '', 1.0
        only = [test('lock', RESOURCE_LOCK=['x']), test('setup', FIXTURES_SETUP='f'),
                test('user', FIXTURES_REQUIRED='f'), test('quiet', LABELS=['netns', 'quiet'])]
        _, told, _ = self.run_all([*only, test('a'), test('b', LABELS='sim;m1')], 6, run)
        self.assertEqual([n for n, _ in told], ['a', 'b', 'lock', 'setup', 'user', 'quiet'])
        self.assertEqual({n: beside[n] for n, _ in told[2:]},
                         dict.fromkeys(('lock', 'setup', 'user', 'quiet'), 1))

    def test_a_guest_that_ran_out_of_time_beside_others_runs_again_alone(self):
        runs = []

        def run(t):
            runs.append(t[0])
            late = runs.count(t[0]) == 1
            return int(late), LATE % t[0] if late else '', 1.0
        status, told, out = self.run_all(
            [test('boot', LABELS=['qemu']), test('sim', LABELS=['sim'])], 2, run)
        # Its first run is no result; a test of another kind that is late has failed.
        self.assertEqual((status, told), (1, [('sim', 1), ('boot', 0)]))
        self.assertEqual(sorted(runs), ['boot', 'boot', 'sim'])
        self.assertIn('[note] boot ran out of time beside the other tests: again, alone\n', out)

    def test_a_guest_that_failed_otherwise_is_told_at_once(self):
        def run(t):
            return 1, (LATE % t[0]).replace('Timeout', 'Failed'), 1.0
        self.assertEqual(self.run_all([test('boot', LABELS=['qemu']), test('x')], 2, run)[1],
                         [('boot', 1), ('x', 1)])

    def test_every_time_is_kept_whatever_the_ctests_left_in_the_record(self):
        self.record('old 3 2\na 1 4\n---\nfailed\n')

        def run(t):
            self.record('broken')  # as ctests do that write at once
            return 0, '', {'a': 2.0, 'b': 5.0}[t[0]]
        self.run_all([test('a'), test('b')], 2, run)
        self.assertEqual(self.record(), 'old 3 2\na 2 3\nb 1 5\n---\n')

    def test_an_interrupt_while_the_tests_are_handed_out_ends_it_too(self):
        class Ended(Exception):
            pass
        with patch.object(test_jobs.ThreadPoolExecutor, 'submit', side_effect=KeyboardInterrupt), \
                patch.object(test_jobs.os, '_exit', side_effect=Ended) as leave:
            with self.assertRaises(Ended):
                self.run_all([test('a')], 2, None)
        leave.assert_called_once_with(130)

    def test_an_interrupt_in_the_start_of_a_thread_ends_it_and_another_error_does_not(self):
        late = RuntimeError('release unlocked lock')
        late.__context__ = KeyboardInterrupt()
        for error, left in ((late, 1), (RuntimeError('a defect'), 0)):
            with patch.object(test_jobs.ThreadPoolExecutor, 'submit', side_effect=error), \
                    patch.object(test_jobs.os, '_exit', side_effect=SystemExit) as leave, \
                    self.assertRaises((SystemExit, RuntimeError)):
                self.run_all([test('a')], 2, None)
            self.assertEqual(leave.call_count, left)

    def test_no_wait_for_a_test_is_without_an_end(self):
        # A signal that comes just before such a wait is not heard: a few of a thousand
        # interrupts, so the test below cannot show it.
        with patch.object(test_jobs, 'wait', wraps=test_jobs.wait) as waits:
            self.run_all([test('a')], 2, lambda _: (0, '', 1.0))
        self.assertEqual([c.args[1] for c in waits.call_args_list], [1])

    def test_an_interrupt_ends_it_without_waiting_for_the_tests(self):
        code = ('import sys, time; sys.path.insert(0, %r); import test_jobs\n'
                'def run(t):\n    print("up", flush=True)\n    time.sleep(60)\n'
                'test_jobs.run_all("/nowhere", [("a", ([], {}))], 2, run, None)' % str(
                    Path(test_jobs.__file__).parent))
        with subprocess.Popen([sys.executable, '-c', code], stdout=subprocess.PIPE,
                              text=True) as p:
            p.stdout.readline()
            p.send_signal(2)
            try:
                said = p.communicate(timeout=20)[0]
            finally:
                p.kill()
        self.assertEqual((p.returncode, said), (130, 'test: interrupted\n'))


class Jobs(unittest.TestCase):
    def test_the_option_then_the_environment_then_eight(self):
        with patch.dict(os.environ, CTEST_PARALLEL_LEVEL='3', CMAKE_BUILD_PARALLEL_LEVEL='2'):
            self.assertEqual((test_jobs.jobs(5), test_jobs.jobs()), (5, 3))
            os.environ['CTEST_PARALLEL_LEVEL'] = ''
            self.assertEqual(test_jobs.jobs(), 2)
            del os.environ['CMAKE_BUILD_PARALLEL_LEVEL']
            for have, want in ((32, 8), (4, 4)):
                with patch.object(os, 'sched_getaffinity', return_value=range(have)):
                    self.assertEqual(test_jobs.jobs(), want)


class Check(unittest.TestCase):
    """`check.py test` over it: a stand-in for the ctest of each test."""

    TESTS = {'a': {'LABELS': ['build-target:x']}, 'slow': {'LABELS': ['long', 'build-target:x']},
             'b': {'LABELS': 'sim;build-target:x'}}

    def run_it(self, *argv, fails=()):
        ran = []

        def run(cmd, log, **_):
            name = cmd[cmd.index('-R') + 1].strip('^$')
            ran.append((name, threading.current_thread() is threading.main_thread()))
            return int(name in fails), '', 0.5
        out = io.StringIO()
        with patch.object(sys, 'argv', ['check.py', 'test', '-p', 'p', *argv]), \
                patch.object(check, 'configured_here', return_value=True), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed', return_value=True), \
                patch.object(check, 'planned_steps', return_value=0), \
                patch.object(check, 'test_names', return_value=list(self.TESTS)), \
                patch.object(check, 'find_tests', return_value={
                    n: (['/x'], props) for n, props in self.TESTS.items()}), \
                patch.object(check, 'build', return_value=True), \
                patch.object(check, 'keep_failed', side_effect=lambda log: log), \
                patch.object(check, 'run', side_effect=run), \
                patch.object(test_jobs, 'keep_costs'), contextlib.redirect_stdout(out):
            status = check.main()
        return status, ran, out.getvalue()

    def test_each_test_has_a_ctest_and_a_line_of_its_own(self):
        status, ran, out = self.run_it('-j', '2', 'a,b', fails=['b'])
        self.assertEqual((status, sorted(ran)), (1, [('a', False), ('b', False)]))
        self.assertEqual([line for line in out.splitlines() if line.startswith('[')],
                         ['[ok] test p a (0.5 s)', '[FAIL] test p b (0.5 s)'])
        self.assertIn('    log: build/logs/p-test-b.log\n', out)

    def test_one_job_runs_them_in_turn(self):
        self.assertEqual(self.run_it('-j', '1', 'a,b')[1], [('a', True), ('b', True)])

    def test_beside_another_preset_one_test_takes_its_place_too(self):
        taken = []

        class Room(test_jobs.preset_runs.NoRoom):
            shared = True

            def one(self):
                taken.append('one')
                return super().one()

            def build(self, steps):
                taken.append(('build', steps))
                return super().build(steps)
        with patch.object(test_jobs.preset_runs, 'room', Room()):
            self.assertEqual(self.run_it('a')[1], [('a', False)])
        self.assertEqual(taken, [('build', 0), 'one'])

    def test_a_build_beside_that_of_another_preset_ends_with_its_call(self):
        for shared in (False, True):
            with patch.object(check, 'ensure_configured', return_value=True), \
                    patch.object(check, 'stale_steps', return_value=[]), \
                    patch.object(test_jobs.preset_runs.room, 'shared', shared), \
                    contextlib.redirect_stdout(io.StringIO()), \
                    patch.object(check, 'run', return_value=(0, '', 0.1)) as run:
                check.build('p', ['a'])
            self.assertEqual(run.call_args.kwargs.get('contained', False), shared)

    def test_a_label_leaves_tests_out_and_says_which(self):
        status, ran, out = self.run_it('--without', 'long,quiet', 'a,slow,b')
        self.assertEqual((status, sorted(n for n, _ in ran)), (0, ['a', 'b']))
        self.assertIn('[skip] labelled long or quiet: slow\n', out)
        self.assertNotIn('[note]', out)
        status, ran, out = self.run_it('--without', 'lnog', 'a,slow')
        self.assertEqual((status, len(ran)), (0, 2))
        self.assertIn('[note] --without lnog: no test here has such a label, all run\n', out)
        status, ran, out = self.run_it('--without', 'long', 'slow')
        self.assertEqual((status, ran), (1, []))  # nothing ran: no pass
        self.assertIn('[skip] no test of p is left\n', out)


if __name__ == '__main__':
    unittest.main()
