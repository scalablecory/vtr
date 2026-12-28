"""tools/failures.py: the last line of a failed `check.py test` or `gate` names every failed test
and step with its first failure, whatever passed after it. ctest itself runs the fixtures' tests.
Mutations: tools/tests/failures_mutations.json."""
import argparse
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import failures  # noqa: E402
import gate  # noqa: E402
import gate_checks  # noqa: E402

CHECKED = 'a.cpp:3: check failed: n == 2'


class OneTest(unittest.TestCase):
    """`check.py test` with each test's run a fake: {(preset, test): (status, output)}."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = d.name

    def last(self, runs, **more):
        args = argparse.Namespace(preset='p,q', test='', filter=None, timeout=None)
        vars(args).update(more)

        def preset(args, preset, several=None):
            got = []
            for (on, name), (st, out) in runs.items():
                if on == preset:
                    several is not None and several.append(name)
                    got.append(check.tell_test(args, on, name, (
                        st, out, 1.0, self.dir + '/log', None)))
            return check.worst(got)
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'LOGS', self.dir), \
                patch.object(check, 'record_result'), \
                patch.object(check, 'keep_failed', side_effect=lambda log, **_: log), \
                patch.object(check, 'test_preset', side_effect=preset), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.status = check.cmd_test(args)
        return out.getvalue().splitlines()[-1]

    def test_each_failed_test_and_its_first_failure_come_after_all_that_passed(self):
        runs = {('p', 'x_test'): (1, '7: ../../%s\n7:   values: 1, 2\n7: b.cpp:9: check failed: '
                                  'z\n' % CHECKED),
                ('p', 'y_test'): (0, ''),
                ('q', 'z_test'): (1, 'FAILED: no server\n'),
                ('q', 'last_test'): (0, '')}
        self.assertEqual(self.last(runs), 'test: FAILED: p x_test: %s (values: 1, 2); q z_test: '
                         'FAILED: no server' % CHECKED)
        self.assertEqual(self.status, 1)

    def test_a_pass_says_nothing_of_it_and_nothing_stays_of_the_run_before(self):
        self.last({('p', 'x_test'): (1, CHECKED)})
        self.assertNotIn('FAILED', self.last({('p', 'x_test'): (0, ''), ('q', 'x_test'): (0, '')}))
        self.assertEqual(self.status, 0)
        self.assertEqual(self.last({('p', 'y_test'): (1, CHECKED)}),
                         'test: FAILED: p y_test: ' + CHECKED)

    def test_a_preset_that_printed_itself_why_it_stopped_is_named_after_the_others(self):
        for status, line in ((1, '[FAIL] two is no test binary'), (2, '[REFUSED] too much:')):
            def stopped(args, preset, name, ran, status=status, line=line):
                print(line if preset == 'p' else '[ok] y')
                return status if preset == 'p' else 0
            with patch.object(check, 'tell_test', side_effect=stopped):
                self.assertEqual(self.last({('p', 'x'): (1, ''), ('q', 'y'): (0, '')}),
                                 'test: FAILED: p: ' + line.partition('] ')[2].rstrip(':'))

    def test_a_test_that_skipped_and_one_that_is_nowhere_are_named_too(self):
        with patch.object(check, 'told_known_skip', return_value=False), \
                patch.object(check, 'sort_absent', return_value=([], ['gone'])), \
                patch.object(check, 'tell_unknown'):
            self.assertEqual(
                self.last({('p', 'x_test'): (0, '2 cases, 1 skipped\n')}, test='x_test,gone'),
                'test: FAILED: p x_test: SKIPPED (whole or in part), not passed: 2 cases, 1 '
                'skipped; on none of p, q: gone')

    def test_a_failure_with_no_word_of_it_gives_the_last_line_where_a_traceback_has_its_error(self):
        self.assertEqual(failures.first(['Traceback (most recent call last):', '  File "x"',
                                         'KeyError']), 'KeyError')


class First(unittest.TestCase):
    def test_what_only_tells_how_it_went_on_is_no_failure(self):
        self.assertEqual(failures.first(['failed tests: a', '3: values: 1', '', '3: panic: x']),
                         'panic: x')
        self.assertEqual(failures.first(['[ok] tidy', 'log: x']), '')

    def test_a_command_s_own_last_line_is_taken_for_its_failures(self):
        self.assertEqual(failures.first(['[FAIL] test p x', '    a', 'test: FAILED: p x: a']),
                         'p x: a')

    def test_a_long_reason_is_cut_and_past_ten_failures_the_names_alone_are_told(self):
        self.assertEqual(len(failures.first(['x' * 500])), failures.LONGEST)
        failures.start()
        self.addCleanup(failures.start)
        for i in range(12):
            failures.note('t%d' % i, 'why%d' % i)
        told = failures.told()
        self.assertIn('t9: why9; t10; t11', told)


class Gate(unittest.TestCase):
    TESTS = {'good': 'echo fine', 'bad': 'echo "a.cpp:1: check failed: one"; exit 1',
             'worse': 'sleep 0.3; echo "b.cpp:2: check failed: two"; kill -11 $$'}

    def setUp(self):
        failures.start()
        self.addCleanup(failures.start)

    def test_each_failed_test_of_a_ctest_run_has_the_first_failure_of_its_own(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d, 'CTestTestfile.cmake').write_text(''.join(
                'add_test(%s "/bin/sh" "-c" [[%s]])\n' % t for t in self.TESTS.items()))
            out = subprocess.run(['ctest', '-V', '-j4'], cwd=d, text=True, timeout=60,
                                 capture_output=True).stdout
        gate.note_failed('p', 'tcp', out)
        self.assertEqual(sorted(failures.found), [
            ('p bad', 'a.cpp:1: check failed: one'),
            ('p worse', 'SIGSEGV, b.cpp:2: check failed: two')])

    def test_a_ctest_run_that_lists_no_test_is_noted_as_the_step(self):
        gate.note_failed('p', 'tcp', 'ctest could not start\n')
        self.assertEqual(failures.found, [('tests p tcp', 'ctest could not start')])

    def test_a_step_that_failed_without_a_report_is_named(self):
        with patch.object(gate, 'gate_tests_on', return_value=False), \
                contextlib.redirect_stdout(io.StringIO()):
            gate.gate_component('tcp', 'libraries/net/tcp', 'p', {'tests'})
        self.assertEqual(failures.found, [('tests p tcp', '')])

    def test_a_check_before_the_tests_is_named_once(self):
        def coverage(_):
            failures.note('its own words')
            return False
        for how, want in ((dict(return_value=False), 'tidy coverage'),
                          (dict(side_effect=coverage), 'its own words')):
            failures.start()
            with patch.object(gate_checks, 'tidy_coverage', **how), \
                    patch.object(check, 'cmd_lint', return_value=0), \
                    patch.object(check, 'changed_files', return_value=[]), \
                    patch.object(check, 'ensure_configured', return_value=True), \
                    patch.object(check, 'refreshed', return_value=True), \
                    patch.object(gate_checks.early_checks, 'side_by_side',
                                 return_value=lambda: []), \
                    contextlib.redirect_stdout(io.StringIO()):
                gate_checks.prechecks([], {}, None, False, False, gate.GATE_STEPS)
            self.assertEqual(failures.found, [(want, '')])


if __name__ == '__main__':
    unittest.main()
