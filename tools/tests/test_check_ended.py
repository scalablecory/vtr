"""tools/check.py: a test that SIGKILL or SIGTERM ended is named so (tools/mutate/oracle.py
takes it for no verdict), one that crashed says its own signal, a kill for memory and the
peak resident size are told (tools/memory_use.py), and a skipped one says why. ctest itself
runs the fixtures' tests. Mutations: tools/tests/mutate_mutations.json and
memory_use_mutations.json there."""
import argparse
import contextlib
import io
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import memory_use  # noqa: E402

TESTS = {'killed': 'kill -9 $$', 'asked': 'kill -15 $$', 'crashed': 'kill -11 $$',
         'aborted': 'kill -6 $$', 'failed': 'exit 1',
         'quotes': 'echo "1/1 Test #9: x ..Subprocess killed***Exception: 0 sec"; exit 1',
         'skipped': "echo 'SKIP: no curl here'; exit 77"}


class Ended(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        text = ''.join('add_test(%s "/bin/sh" "-c" [[%s]])\n' % t for t in TESTS.items())
        (self.dir / 'CTestTestfile.cmake').write_text(
            text + 'set_tests_properties(skipped PROPERTIES SKIP_RETURN_CODE 77)\n')

    def ctest(self, name):
        p = subprocess.run(['ctest', '-R', '^%s$' % name, '-V'], cwd=self.dir, text=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        return p.returncode, p.stdout

    def run_test(self, status, output):
        """What check.py prints for a test whose run gave this."""
        args = argparse.Namespace(timeout=None, filter=None)
        with patch.object(check, 'LOGS', str(self.dir)), \
                patch.object(check, 'run', side_effect=lambda cmd, log, **kw: (
                    Path(log).write_text(output), (status, output, 1.0))[1]), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.status = check.run_one_test(args, 'p', '/nowhere', 'x', ['x'], {})
        return out.getvalue()

    def test_only_a_signal_from_outside_is_named(self):
        got = {name: check.ended_by(*self.ctest(name)) for name in TESTS}
        self.assertEqual(got, dict.fromkeys(TESTS) | {'killed': 'SIGKILL', 'asked': 'SIGTERM'})

    def test_the_status_of_a_program_run_without_ctest_says_it(self):
        got = {st: check.ended_by(st, '') for st in (137, 143, -9, -15, 139, 134, 124, 1, 0)}
        self.assertEqual(got, dict.fromkeys(got) | {137: 'SIGKILL', 143: 'SIGTERM',
                                                    -9: 'SIGKILL', -15: 'SIGTERM'})

    def test_the_failure_says_which_signal(self):
        line = '    check.py: the test was ended by SIG%s, not by a failed check\n'
        self.assertIn(line % 'KILL', self.run_test(*self.ctest('killed')))
        self.assertIn(line % 'TERM', self.run_test(143, ''))
        crashed = self.run_test(*self.ctest('crashed'))
        self.assertNotIn('was ended by', crashed)
        self.assertIn('    check.py: the test crashed: SIGSEGV\n', crashed)
        self.assertNotIn('crashed', self.run_test(*self.ctest('failed')))
        self.assertNotIn('crashed', self.run_test(*self.ctest('killed')))

    def test_a_program_s_own_status_names_its_fault_only_without_ctest(self):
        for st, name in ((134, 'SIGABRT'), (139, 'SIGSEGV'), (135, 'SIGBUS')):
            self.assertEqual(check.ended_notes(st, '', True),
                             ['check.py: the test crashed: ' + name])
            self.assertEqual(check.ended_notes(st, '', False), [])
        self.assertEqual(check.ended_notes(1, '', True), [])

    def test_a_kill_for_memory_is_said_and_the_peak_with_it(self):
        oom = "check.py: the kernel killed 2 processes for memory during the run (this " \
              "machine's count, /proc/vmstat)"
        peak = 'check.py: peak resident size 1500 MB (its largest process)'
        for before, after, peak_bytes, want in (
                (3, 5, 1.5e9, [peak, oom]), (3, 3, 1.5e9, [peak]), (3, 5, None, [oom]),
                (None, 5, None, []), (3, None, None, [])):
            self.assertEqual(memory_use.lines(peak_bytes, before, after), want)
        both = 'a\n%s\n%s\n' % (peak, oom)
        self.assertEqual(memory_use.notes(both, False), [oom, peak])
        self.assertEqual(memory_use.notes(peak + '\n', True), [peak])
        self.assertEqual(memory_use.notes(peak + '\n', False), [])
        self.assertEqual(memory_use.notes('7: ' + oom + '\n7: ' + peak + '\n', True), [])
        out = self.run_test(1, both)
        self.assertIn('    %s\n    %s\n' % (oom, peak), out)
        self.assertNotIn('peak', self.run_test(1, 'the last line\n%s\n' % peak))

    def test_the_kernel_s_count_is_read_where_there_is_one(self):
        f = self.dir / 'vmstat'
        f.write_text('nr_free_pages 12\nxoom_kill 9\noom_kill 41\n')
        self.assertEqual(memory_use.oom_kills(str(f)), 41)
        f.write_text('nr_free_pages 12\n')
        self.assertIsNone(memory_use.oom_kills(str(f)))
        self.assertIsNone(memory_use.oom_kills(str(f) + '.none'))

    @unittest.skipUnless(sys.platform == 'linux', 'only a contained run is measured')
    def test_the_log_of_a_test_ends_with_its_own_peak(self):
        def peak(size, **kw):
            log = self.dir / 'run.log'
            script = 'x = bytearray(b"1") * %d' % size
            out = check.run(['sh', '-c', '"$0" -c "$1"; echo done', sys.executable, script],
                            str(log), timeout=60, **kw)[1]
            self.assertEqual(log.read_text(), out)
            return out
        with patch.object(memory_use, 'oom_kills', side_effect=[4, 5]):
            out = peak(200_000_000, memory=True)
        m = re.search(r'\ndone\ncheck\.py: peak resident size (\d+) MB \(its largest process\)\n'
                      r'check\.py: the kernel killed 1 process for memory .*\n$', out)
        self.assertTrue(m, out)
        self.assertTrue(200 <= int(m.group(1)) < 300, out)
        # The next run is measured on its own, not at the highest so far.
        m = re.search(r'size (\d+) MB', peak(1, memory=True))
        self.assertLess(int(m.group(1)), 100)
        self.assertTrue(peak(1).endswith('\ndone\n'))

    def test_a_skipped_test_says_why(self):
        out = self.run_test(*self.ctest('skipped'))
        self.assertIn('SKIPPED (whole or in part), not passed', out)
        self.assertRegex(out, r'\n    \d+: SKIP: no curl here\n')
        self.assertTrue(out.startswith('[FAIL] '), out)

    def test_a_skip_known_on_this_machine_is_no_failure_and_no_pass(self):
        known = [{'test': '^x$', 'preset': '^p$', 'reason': 'no curl', 'why': 'curl is missing'}]
        says = 'Start 1: x\n1: skipped: %s\n1: a line\n'
        end = '1/1 Test #1: x ....***Skipped 0.01 sec\n'
        with patch.object(check.known_skips, 'here', return_value=known):
            out = self.run_test(0, (says % 'no curl here') + end)
            self.assertEqual(self.status, check.KNOWN_SKIPS)
            self.assertEqual(out, '[SKIP] test p x: SKIPPED, not passed; known on this machine: '
                                  'curl is missing (1.0 s)\n    1: skipped: no curl here\n')
            for text in ('no memory', 'no curl here\n1: skipped: no memory'):
                out = self.run_test(0, (says % text) + end)
                self.assertEqual(self.status, 1)
                self.assertTrue(out.startswith('[FAIL] '), out)
            # A test that failed is one, whatever it skipped first.
            self.run_test(8, (says % 'no curl here') + '1/1 Test #1: x ....***Failed 0.01 sec\n')
            self.assertEqual(self.status, 1)

    def test_a_failure_counts_before_what_did_not_run_and_that_before_a_skip(self):
        for statuses, want in (((), 0), ((0, 0), 0), ((0, 4), 4), ((4, 2, 0), 2), ((4, 2, 1), 1)):
            self.assertEqual(check.worst(statuses), want)


if __name__ == '__main__':
    unittest.main()
