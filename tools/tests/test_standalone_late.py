"""tools/standalone_late.py: which tests are named before the standalone build, by `check.py test`
and by the gate. Mutations: standalone_late_mutations.json."""
import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import gate  # noqa: E402
import standalone_late  # noqa: E402

LINE = '[note] likely over its time limit in the standalone build, whose code is not optimized ' \
    '(tests take up to 5 times as long there): %s; shrink or split it, or give it a TIMEOUT\n'


class Late(unittest.TestCase):
    def late(self, times, recorded=None, limit=60.0, **labels):
        self.asked = []

        def properties(names):
            self.asked += names
            return {n: {'TIMEOUT': limit, 'LABELS': labels.get(n, [])} for n in names}
        with patch.object(standalone_late, 'recorded', return_value=recorded or {}):
            return [f[0] for f in standalone_late.late(times, properties, '/none')]

    def test_five_times_its_time_is_over_the_limit_the_longest_first(self):
        self.assertEqual(self.late({'at': 12.0, 'over': 12.1, 'far': 30.0}), ['far', 'over'])

    def test_what_takes_less_than_two_seconds_is_not_looked_at(self):
        self.assertEqual(self.late({'a': 1.9, 'b': 2.0}, limit=5.0), ['b'])
        self.assertEqual(self.asked, ['b'])
        self.assertEqual(self.late({'a': 1.9}), [])
        self.assertEqual(self.asked, [])

    def test_a_test_without_a_limit_or_not_run_there_is_not_named(self):
        self.assertEqual(self.late({'a': 99.0}, limit=None), [])
        self.assertEqual(self.late({'a': 99.0, 'b': 99.0, 'c': 99.0, 'd': 99.0}, a=['netns'],
                                   b='x;qemu', c=['interop-runner'], d=['long']), ['d'])

    def test_its_own_time_there_wins_over_the_factor(self):
        self.assertEqual(self.late({'a': 20.0, 'b': 20.0, 'c': 20.0}, {'a': 30.0, 'b': 30.1}),
                         ['b', 'c'])

    def test_the_line_says_the_time_the_limit_and_what_is_known(self):
        self.assertEqual(standalone_late.note([('a', 14.04, 60.0, None), ('b', 13.0, 60.0, 40.0)])
                         + '\n', LINE % 'a 14.0 of 60 s, b 13.0 of 60 s, 40 s there before')
        self.assertIsNone(standalone_late.note([]))


class Recorded(unittest.TestCase):
    def test_the_longest_time_of_every_checkout(self):
        with tempfile.TemporaryDirectory() as d:
            here, other = os.path.join(d, 'here [1]'), os.path.join(d, 'other')

            def git(*words):
                subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.com',
                                *words], cwd=here, check=True, capture_output=True)
            os.mkdir(here)
            git('init')
            git('commit', '--allow-empty', '-m', 'x')
            git('worktree', 'add', other)
            for checkout, tree, text in (
                    (here, 'a', 'x_test 2 3.5\ny_test 1 9\n---\n'),
                    (other, 'b', 'x_test 1 4.5\ny_test 1 2\nz_test 0 0\n---\n')):
                folder = Path(checkout, 'build/standalone', tree, 'Testing/Temporary')
                folder.mkdir(parents=True)
                (folder / 'CTestCostData.txt').write_text(text, encoding='ascii')
            for root in (here, other):
                self.assertEqual(standalone_late.recorded(root), {'x_test': 4.5, 'y_test': 9.0})


class Said(unittest.TestCase):
    """The line, by the two that run the tests."""

    def infos(self, preset, names):
        tree = os.path.join(check.ROOT, 'build', preset, 'vtr')
        return {n: (['/x'], {'TIMEOUT': 60.0, 'LABELS': ['build-target:x'],
                             'WORKING_DIRECTORY': os.path.join(tree, n.split('_')[0])})
                for n in names}

    def around(self):
        return (patch.object(check, 'ctest_infos', side_effect=self.infos),
                patch.object(check, 'component_dir', side_effect={
                    'fat': 'libraries/storage/fat', 'uring': 'hal/linux/uring',
                    'web-app': 'examples/web-app'}.get),
                patch.object(standalone_late, 'recorded', return_value={}))

    def ask(self, *argv, preset='linux-gcc', status=0):
        out, names = io.StringIO(), argv[-1].split(',')
        with contextlib.ExitStack() as stack:
            for one in (*self.around(),
                        patch.object(sys, 'argv', ['check.py', 'test', '-p', preset, *argv]),
                        patch.object(check, 'configured_here', return_value=True),
                        patch.object(check, 'ensure_configured', return_value=True),
                        patch.object(check, 'refreshed', return_value=True),
                        patch.object(check, 'planned_steps', return_value=0),
                        patch.object(check, 'test_names', return_value=names),
                        patch.object(check, 'find_tests', side_effect=self.infos),
                        patch.object(check, 'build', return_value=True),
                        patch.object(check, 'keep_failed', side_effect=lambda log: log),
                        patch.object(check, 'record_result'),
                        patch.object(check, 'run', return_value=(status, '', 14.0)),
                        patch.object(check.test_jobs, 'keep_costs'),
                        contextlib.redirect_stdout(out)):
                stack.enter_context(one)
            check.main()
        return ''.join(l + '\n' for l in out.getvalue().splitlines() if 'standalone' in l)

    def test_after_a_test_that_passed_on_gcc(self):
        for jobs in ('1', '2'):
            self.assertEqual(self.ask('-j', jobs, 'fat_a,uring_b'),
                             LINE % 'fat_a 14.0 of 60 s, uring_b 14.0 of 60 s')
        self.assertEqual(self.ask('fat_a', preset='linux-clang'), '')  # another compiler's time
        self.assertEqual(self.ask('fat_a', status=1), '')

    def test_what_has_no_standalone_build_is_not_named(self):
        self.assertEqual(self.ask('fat_a,web-app_b,gone_c'), LINE % 'fat_a 14.0 of 60 s')

    def test_the_gate_says_it(self):
        run = '1/1 Test #1: fat_a .....   Passed    14.00 sec\n' \
            '100% tests passed, 0 tests failed out of 1\n'
        for preset, said in (('linux-gcc', '    ' + LINE % 'fat_a 14.0 of 60 s'),
                             ('linux-clang', '')):
            out = io.StringIO()
            with contextlib.ExitStack() as stack:
                for one in (*self.around(),
                            patch.object(check, 'ensure_configured', return_value=True),
                            patch.object(gate, 'build_tests', return_value=(
                                [('fat_a', '/x', set())], True)),
                            patch.object(check, 'run', return_value=(0, run, 0.0)),
                            patch.object(check, 'build', return_value=True),
                            contextlib.redirect_stdout(out)):
                    stack.enter_context(one)
                gate.gate_tests_on(preset, 'fat')
            self.assertEqual(''.join(l + '\n' for l in out.getvalue().splitlines()
                                     if 'standalone' in l), said)


if __name__ == '__main__':
    unittest.main()
