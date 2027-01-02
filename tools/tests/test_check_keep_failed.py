"""check.py test keeps each failed run's log under its own name, so a passing rerun of a flaky
test does not overwrite the failure; a passing run keeps nothing, and old copies are pruned."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check


class KeepFailed(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = self.tmp.name
        self.log = os.path.join(self.dir, 'kvm-x86_64-test-hello_web_qemu.log')

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, text):
        with open(self.log, 'w') as f:
            f.write(text)

    def copies(self):
        return sorted(p for p in os.listdir(self.dir) if '.failed-' in p)

    def test_copy_is_named_for_the_run_and_holds_the_log(self):
        self.write('first failure\n')
        when = time.mktime((2026, 12, 16, 17, 58, 32, 0, 0, -1))
        kept = check.keep_failed(self.log, now=when)
        self.assertEqual(os.path.basename(kept),
                         'kvm-x86_64-test-hello_web_qemu.failed-20261216-175832.log')
        self.assertEqual(Path(kept).read_text(), 'first failure\n')
        self.assertEqual(Path(self.log).read_text(), 'first failure\n')  # the log stays

    def test_two_failures_in_one_second_keep_both(self):
        when = time.mktime((2026, 12, 16, 17, 58, 32, 0, 0, -1))
        self.write('one\n')
        first = check.keep_failed(self.log, now=when)
        self.write('two\n')
        second = check.keep_failed(self.log, now=when)
        self.assertNotEqual(first, second)
        self.assertEqual(Path(first).read_text(), 'one\n')
        self.assertEqual(Path(second).read_text(), 'two\n')

    def test_only_the_newest_copies_are_kept(self):
        # Six runs, two a second: the one removed is the first of the first second's pair.
        for i in range(check.KEEP_FAILED + 1):
            self.write('run %d\n' % i)
            # Two in one second too: the counter orders them after the first.
            check.keep_failed(self.log, now=1_800_000_000 + i // 2)
        left = self.copies()
        self.assertEqual(len(left), check.KEEP_FAILED)
        texts = sorted(Path(self.dir, p).read_text() for p in left)
        self.assertEqual(texts, ['run %d\n' % i for i in range(1, check.KEEP_FAILED + 1)])

    def test_another_tests_copies_are_left_alone(self):
        other = os.path.join(self.dir, 'kvm-x86_64-test-hello_web_qemu_dns6.failed-1.log')
        Path(other).write_text('other\n')
        for i in range(check.KEEP_FAILED + 1):
            self.write('run %d\n' % i)
            check.keep_failed(self.log, now=1_800_000_000 + i)
        self.assertTrue(os.path.exists(other))

    def run_test(self, status, output):
        args = argparse.Namespace(timeout=None, filter=None)
        with patch.object(check, 'LOGS', self.dir), \
                patch.object(check, 'run', side_effect=lambda cmd, log, **kw: (
                    Path(log).write_text(output), (status, output, 1.0))[1]), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            result = check.run_one_test(args, 'kvm-x86_64', '/nowhere', 'hello_web_qemu',
                                        ['python3', 'hello_qemu_test.py'], {})
        return result, out.getvalue()

    def test_a_failed_run_reports_its_kept_copy(self):
        result, out = self.run_test(1, 'hello_qemu FAILED: no log line\n')
        self.assertEqual(result, 1)
        left = self.copies()
        self.assertEqual(len(left), 1)
        self.assertIn('log: ' + os.path.relpath(os.path.join(self.dir, left[0]), check.ROOT),
                      out)
        self.assertEqual(Path(self.dir, left[0]).read_text(), 'hello_qemu FAILED: no log line\n')

    def test_a_passing_run_keeps_nothing(self):
        result, _ = self.run_test(0, 'hello_qemu ok\n')
        self.assertEqual(result, 0)
        self.assertEqual(self.copies(), [])


class LogPath(unittest.TestCase):
    def test_the_log_of_many_tests_has_a_name_that_a_file_can_have(self):
        with tempfile.TemporaryDirectory() as d, patch.object(check, 'LOGS', d):
            many = 'gate-precheck frames (%s' % ', '.join('a_test_%d' % i for i in range(60))
            one, other = check.log_path(many + ')'), check.log_path(many + ', b)')
            Path(one).write_text('')
            self.assertNotEqual(one, other)
            self.assertEqual(check.log_path('linux gcc'), os.path.join(d, 'linux_gcc.log'))


if __name__ == '__main__':
    unittest.main()
