"""tools/repeat.py: the calls that it takes, and what it says of runs that pass, fail and hang. The
commands are small shell scripts and test files in a directory of the test's own, where the logs
go too."""
import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import repeat  # noqa: E402

# Counts its runs in a file, one line each, and fails in the 3rd and the 5th.
SOME_FAIL = '''echo x >> %s/count
n=$(wc -l < %s/count)
echo "run $n"
if [ $n = 3 ] || [ $n = 5 ]; then echo "expected 7, got $n"; exit 4; fi
'''


class Repeat(unittest.TestCase):
    def setUp(self):
        there = tempfile.TemporaryDirectory()
        self.addCleanup(there.cleanup)
        self.dir = Path(there.name)

    def run_it(self, *argv):
        """(status, stdout, stderr) of a call."""
        out, err = io.StringIO(), io.StringIO()
        with patch.object(repeat, 'LOGS', str(self.dir / 'logs')), \
                patch.object(repeat, 'ROOT', str(self.dir)), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = repeat.main(list(argv))
        return status, out.getvalue(), err.getvalue()

    def logs(self, name='sh'):
        return sorted(os.listdir(self.dir / 'logs' / ('repeat-' + name)))

    def script(self, text):
        return '--', 'sh', '-c', text

    def test_every_run_passes(self):
        status, out, _ = self.run_it('3', *self.script('echo hello'))
        self.assertEqual(status, 0)
        self.assertRegex(out, r'^repeat: 3 of 3 passed; [\d.]+ / [\d.]+ / [\d.]+ s '
                              r'\(min / median / max\)\nslowest: run \d, [\d.]+ s, log: \S+\n$')
        self.assertEqual(len(self.logs()), 1)  # the slowest one's
        self.assertIn('hello', (self.dir / 'logs/repeat-sh' / self.logs()[0]).read_text())

    def test_the_same_failure_is_shown_once_with_its_count_and_logs(self):
        text = SOME_FAIL % (self.dir, self.dir)
        status, out, _ = self.run_it('6', *self.script(text))
        self.assertEqual(status, 1)
        self.assertIn('repeat: 4 of 6 passed; ', out)
        self.assertRegex(out, r'2 time\(s\), first in run 3: exit status 4 \([\d.]+ s\)\n'
                              r'    run 3\n    expected 7, got 3\n'
                              r'    log: logs/repeat-sh/3.log, logs/repeat-sh/5.log\n')
        self.assertLessEqual({'3.log', '5.log'}, set(self.logs()))
        self.assertLessEqual(len(self.logs()), 3)

    def test_two_kinds_of_failure_are_shown_apart(self):
        text = 'echo x >> {0}/n; [ $(wc -l < {0}/n) = 1 ] && echo one || echo two; exit 1'
        out = self.run_it('3', *self.script(text.format(self.dir)))[1]
        self.assertLess(out.index('2 time(s), first in run 2'),
                        out.index('1 time(s), first in run 1'))

    def test_a_run_past_the_limit_is_ended_with_what_it_started(self):
        status, out, _ = self.run_it('1', '--timeout', '1', *self.script(
            'sleep 600 & echo $! > %s/pid; echo begun; wait' % self.dir))
        self.assertEqual(status, 1)
        self.assertIn('first in run 1: ended after 1 s', out)
        self.assertIn('    begun\n', out)
        pid = int((self.dir / 'pid').read_text())
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)

    def test_it_stops_after_that_many_failures(self):
        status, out, _ = self.run_it('9', '--stop', '2', *self.script(
            'echo x >> %s/count; exit 1' % self.dir))
        self.assertEqual((status, (self.dir / 'count').read_text()), (1, 'x\n' * 2))
        self.assertIn('repeat: 0 of 2 passed;', out)
        self.assertIn('; stopped, 7 of 9 did not run\n', out)

    def test_runs_side_by_side(self):
        # Each waits for the other's file: one at a time neither would end before the limit.
        (self.dir / 'n').touch()
        text = 'echo x >> {0}/n; until [ $(wc -l < {0}/n) = 2 ]; do sleep 0.01; done'.format(
            self.dir)
        self.assertEqual(self.run_it('2', '-j', '2', '--timeout', '20', *self.script(text))[0], 0)

    def test_a_test_file_runs_eight_at_a_time_and_200_times(self):
        path = self.dir / 'test_x.py'
        path.write_text('print("hello")\n')
        command, a = repeat.arguments([str(path)])
        self.assertEqual((command, a.count, a.jobs, a.name),
                         ([sys.executable, str(path)], 200, 8, 'test_x'))
        self.assertEqual(repeat.arguments([str(path), '5', '-j', '2'])[1].jobs, 2)
        self.assertEqual(repeat.arguments(['5', '--', 'ls'])[1].jobs, 1)
        status, out, _ = self.run_it(str(path), '2')
        self.assertEqual((status, len(self.logs('test_x'))), (0, 1), out)

    def test_a_wrong_call_runs_nothing(self):
        for argv, why in ((['3', '--'], 'no command after --'),
                          (['3'], '3 is no test file'),
                          (['no_such.py'], 'no_such.py is no test file'),
                          (['0', '--', 'ls'], 'how many runs?'),
                          (['x', '--', 'ls'], 'A number, not x'),
                          (['3', '-j', '-1', '--', 'ls'], '-j and --timeout'),
                          (['3', '--', 'no-such-program'], 'no program no-such-program')):
            with self.subTest(argv):
                status, out, err = self.run_it(*argv)
                self.assertEqual((status, out), (2, ''))
                self.assertIn(why, err)
        self.assertFalse((self.dir / 'logs').exists())


if __name__ == '__main__':
    unittest.main()
