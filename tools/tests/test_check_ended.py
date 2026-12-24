"""tools/check.py: a test that SIGKILL or SIGTERM ended is named so (tools/mutate/oracle.py
takes it for no verdict), and a skipped one says why. ctest itself runs the fixtures' tests.
Mutations: tools/tests/mutate_mutations.json."""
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
            check.run_one_test(args, 'p', '/nowhere', 'x', ['x'], {})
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
        self.assertNotIn('was ended by', self.run_test(*self.ctest('crashed')))

    def test_a_skipped_test_says_why(self):
        out = self.run_test(*self.ctest('skipped'))
        self.assertIn('SKIPPED (whole or in part), not passed', out)
        self.assertRegex(out, r'\n    \d+: SKIP: no curl here\n')


if __name__ == '__main__':
    unittest.main()
