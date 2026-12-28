"""tools/check.py test: `--show REGEX` prints a test's matching lines, a failed check's values
reach the summary from ctest's numbered output, and a wrong name says which preset has the
test or what the word was meant to be. Mutations: tools/tests/check_show_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402


class Excerpt(unittest.TestCase):
    def test_every_failed_check_has_its_values_under_ctest_and_without(self):
        text = ('a.cpp:3: check failed: a == b\n    values: 1, 2\nnoise\n'
                'a.cpp:4: check failed: c == d\n    values: "x", "y"\nFAILED: core: a case\n')
        want = [line for line in text.splitlines() if line != 'noise']
        self.assertEqual(check.test_excerpt(text), want)
        numbered = ''.join('12: %s\n' % line for line in text.splitlines())
        self.assertEqual(check.test_excerpt(numbered), ['12: ' + line for line in want])

    def test_a_sanitizer_s_frames_are_kept_under_ctest(self):
        text = '7: ==9==ERROR: AddressSanitizer: x\n7: READ of size 1\n7:     #0 0x1 in f\n'
        self.assertEqual(check.test_excerpt(text), [
            '7: ==9==ERROR: AddressSanitizer: x', '7:     #0 0x1 in f'])

    def test_the_last_output_of_a_test_that_timed_out_is_shown_beside_what_else_is(self):
        said = '7: qemu_run: boots\n' + ''.join('7: step %d\n' % n for n in range(20))
        end = '1/1 Test #7: a ...***%s 2.00 sec\n\nErrors while running CTest\nOther\n'
        self.assertEqual(check.test_excerpt(said + end % 'Timeout'),
                         ['7: qemu_run: boots', 'its last output:'] +
                         ['7: step %d' % n for n in range(12, 20)])
        self.assertEqual(check.test_excerpt(said + end % 'Failed'), ['7: qemu_run: boots'])

    def test_a_script_that_is_ended_at_its_limit_has_told_what_it_printed(self):
        script = "import time\nprint('asks the server')\ntime.sleep(30)\n"
        with tempfile.TemporaryDirectory() as d, mock.patch.object(
                check, 'test_command', return_value=(
                    [sys.executable, '-c', script], None, None, 2)), \
                mock.patch.object(check, 'log_path', return_value=os.path.join(d, 'log')), \
                mock.patch.dict(os.environ, clear=False) as env:
            env.pop('PYTHONUNBUFFERED', None)
            status, out, *_ = check.started(None, 'linux-gcc', None, 'a', [], {})
        self.assertEqual(status, 124)
        self.assertIn('asks the server', check.test_excerpt(out))

    def test_the_failed_checks_left_out_are_counted(self):
        text = ''.join('a.cpp:%d: check failed: x\n    values: %d, 0\n' % (n, n)
                       for n in range(18))
        got = check.test_excerpt(text)
        self.assertEqual(len(got), 31)
        self.assertEqual(got[-1], '(3 more failed checks; see the log)')


class Show(unittest.TestCase):
    OUT = '$ ctest app\n7: rate 12 MB/s\n7: other\n7: rate 13 MB/s\n1 test(s), 0 failed\n'

    def run_test(self, show, status=0, output=OUT, filter=None, names=('app', 'core_test')):
        args = argparse.Namespace(timeout=None, filter=filter,
                                  show=check.re.compile(show) if show else None)
        with tempfile.TemporaryDirectory() as logs, patch.object(check, 'LOGS', logs), \
                patch.object(check, 'test_names', return_value=list(names)), \
                patch.object(check, 'run', side_effect=lambda cmd, log, **kw: (
                    Path(log).write_text(output), (status, output, 1.0))[1]), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            got = check.run_one_test(args, 'p', '/b', 'app', ['/b/app'], {})
        return got, out.getvalue().splitlines()

    def test_a_passing_test_s_matching_lines_follow_its_status_line(self):
        self.assertEqual(self.run_test('^rate'), (0, [
            '[ok] test p app: 1 test(s), 0 failed (1.0 s)', '    | rate 12 MB/s',
            '    | rate 13 MB/s']))
        self.assertEqual(len(self.run_test(None)[1]), 1)

    def test_a_failing_test_s_too(self):
        got, out = self.run_test('^rate', status=1)
        self.assertEqual((got, out[-2:]), (1, ['    | rate 12 MB/s', '    | rate 13 MB/s']))

    def test_no_match_and_too_many_are_said(self):
        # The command line names the test: it is no output of it.
        self.assertRegex(self.run_test('ctest')[1][-1],
                         r"^    \| \(no line matches 'ctest'; log: .*p-test-app\.log\)$")
        many = 'x\n' + 'rate\n' * (check.SHOW_MOST + 2)
        out = self.run_test('rate', output=many)[1]
        self.assertEqual(len(out), check.SHOW_MOST + 2)
        self.assertIn('(2 more lines match; log: ', out[-1])

    def test_a_filter_that_is_a_test_is_named(self):
        ran_none = 'no test case ran (a filter that matches nothing?)\n'
        line = '    core_test is a test, not a part of a case name: several tests go with ' \
               'commas, app,core_test'
        self.assertIn(line, self.run_test(None, 1, ran_none, filter='core_test')[1])
        self.assertNotIn(line, self.run_test(None, 1, 'failed\n', filter='core_test')[1])
        self.assertNotIn('commas', '\n'.join(self.run_test(None, 1, ran_none, filter='core')[1]))

    def main(self, *argv):
        out = io.StringIO()
        with patch.object(sys, 'argv', ['check.py', 'test'] + list(argv)), \
                patch('mutate.held.refusal', return_value=None), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed'), \
                patch.object(check, 'configured_here', return_value=True), \
                patch.object(check, 'test_names', return_value=['app']), \
                patch.object(check, 'find_tests', return_value={'app': (['/b/app'], {})}), \
                patch.object(check, 'build', side_effect=lambda *_: print('[ok] build') or True), \
                patch.object(check, 'planned_steps', return_value=1), \
                patch.object(check, 'LOGS', self.logs), \
                patch.object(check, 'run', side_effect=lambda cmd, log, **kw: (
                    Path(log).write_text(self.OUT), (0, self.OUT, 1.0))[1]), \
                contextlib.redirect_stdout(out):
            status = check.main()
        return status, out.getvalue()

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.logs = d.name

    def test_the_option_works_for_one_preset_and_several(self):
        for presets in ('p', 'p,q'):
            status, out = self.main('-p', presets, 'app', '--show', 'rate 13')
            self.assertEqual(status, 0, out)
            for p in presets.split(','):
                self.assertIn('[ok] test %s app: 1 test(s), 0 failed (1.0 s)\n'
                              '    | rate 13 MB/s\n' % p, out)
        self.assertNotIn('test p app', self.main('-p', 'p,q', 'app')[1])

    def test_what_it_cannot_do_is_refused(self):
        for argv, why in ((['--show', '(', 'app'], 'no regular expression'),
                          (['--show', 'x', '--repeat', '2', 'app'], '--repeat')):
            status, out = self.main(*argv)
            self.assertEqual(status, check.DID_NOT_RUN)
            self.assertIn(why, out)


class WrongName(unittest.TestCase):
    LISTED = {'p': ['app'], 'q': ['app', 'gone'], 'r': ['gone'], 'bad': ['gone']}

    def find(self, name, listed=None):
        def tests(preset, root):
            if preset == 'bad':
                raise check.cmake_tests.Unsupported('x')
            return self.LISTED[preset]
        out = io.StringIO()
        with patch.object(check, 'ctest_infos', return_value={}), \
                patch.object(check, 'configure', return_value=True), \
                patch.object(check, 'test_names', return_value=self.LISTED['p']), \
                patch.object(check, 'preset_names', return_value=list(self.LISTED)), \
                patch.object(check.cmake_tests, 'test_names', side_effect=tests), \
                contextlib.redirect_stdout(out):
            self.assertEqual(check.find_tests('p', [name]), {})
        return out.getvalue().splitlines()

    def test_a_test_of_another_preset_says_which(self):
        out = self.find('gone')
        self.assertTrue(out[0].startswith("[FAIL] no ctest test named 'gone' in p"), out)
        self.assertEqual(out[1:], [
            '    gone is a test of q, r: tools/check.py test -p q gone'])

    def test_a_program_names_the_test_that_runs_it(self):
        with patch.dict(self.LISTED, p=['app', 'demo_runs']):
            self.assertEqual(self.find('demo')[1:], [
                '    demo is a program; the test that runs it is demo_runs'])
            self.assertEqual(len(self.find('emo')), 1)

    def test_a_preset_given_as_a_test_says_how_to_name_several(self):
        self.assertEqual(self.find('q')[1:], [
            '    q is a preset: several go after -p with commas, -p p,q'])

    def test_a_name_nobody_has_gets_no_second_line(self):
        self.assertEqual(len(self.find('nothing')), 1)

    def test_the_presets_are_those_a_build_can_use(self):
        names = check.preset_names()
        self.assertIn('linux-gcc', names)
        self.assertNotIn('base', names)


if __name__ == '__main__':
    unittest.main()
