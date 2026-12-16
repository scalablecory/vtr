"""tools/mutate/oracle.py: an expected survivor's verdict, `--quiet`'s lines, the run's
summary, and the verdict on a unittest oracle's output."""
import importlib
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1]


def load(name):
    """tools/mutate/NAME, imported by path under the package name vtr_mutate (a plain
    `mutate` could be another tool's module in one discover run)."""
    if 'vtr_mutate' not in sys.modules:
        s = importlib.util.spec_from_file_location(
            'vtr_mutate', TOOLS / 'mutate' / '__init__.py',
            submodule_search_locations=[str(TOOLS / 'mutate')])
        pkg = importlib.util.module_from_spec(s)
        sys.modules['vtr_mutate'] = pkg
        s.loader.exec_module(pkg)
    return importlib.import_module('vtr_mutate.' + name)


oracle = load('oracle')


def entry(**kw):
    m = {'file': 'a.txt', 'from': 'alpha', 'to': 'omega', 'cmd': 'true', 'why': 'w'}
    m.update(kw)
    return m


class Verdicts(unittest.TestCase):
    def verdict(self, raw, m):
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                return oracle.report(raw, '', 'label', m)
            finally:
                sys.stdout = old

    def test_an_expected_survivor_passes(self):
        got = self.verdict('survived', entry(expect='survives'))
        self.assertEqual(got, 'expected')
        self.assertEqual(self.summary([got, 'killed']), 0)

    def test_an_expected_survivor_that_is_killed_fails(self):
        got = self.verdict('killed', entry(expect='survives'))
        self.assertEqual(got, 'unexpected')
        self.assertEqual(self.summary([got]), 1)

    def test_an_unmarked_survivor_fails(self):
        got = self.verdict('survived', entry())
        self.assertEqual(got, 'survived')
        self.assertEqual(self.summary([got]), 1)

    def test_an_invalid_expected_survivor_fails(self):
        got = self.verdict('invalid', entry(expect='survives'))
        self.assertEqual(self.summary([got]), 1)

    def test_quiet_leaves_out_only_the_killed_line(self):
        def lines(verdict, m):
            with tempfile.TemporaryFile('w+') as f:
                old, sys.stdout = sys.stdout, f
                try:
                    got = oracle.report(verdict, 'why', 'label', m, quiet=True)
                finally:
                    sys.stdout = old
                f.seek(0)
                return got, f.read()
        self.assertEqual(lines('killed', entry()), ('killed', ''))
        self.assertTrue(lines('survived', entry())[1].startswith('[SURVIVED] label'))
        self.assertTrue(lines('invalid', entry())[1].startswith('[INVALID] label'))
        self.assertTrue(lines('killed', entry(expect='survives'))[1].startswith('[KILLED'))

    def summary(self, results):
        with open(os.devnull, 'w') as null:
            old, sys.stdout = sys.stdout, null
            try:
                return oracle.summarize(results)
            finally:
                sys.stdout = old


def unittest_output(test_body):
    """The output and exit status of a real unittest run of one failing test and one
    passing test, `test_body` being the failing test's body."""
    src = ('import unittest\n'
           'class T(unittest.TestCase):\n'
           '    def test_a(self):\n        %s\n'
           '    def test_b(self):\n        pass\n'
           'unittest.main()\n' % test_body)
    p = subprocess.run([sys.executable, '-c', src], capture_output=True, text=True,
                       timeout=60)
    return p.stdout + p.stderr, p.returncode


class Classify(unittest.TestCase):
    """The verdict on a unittest oracle's output: a marker quoted in a failure report is
    the test's text, not the oracle's."""

    # The marker is built here, so that a failure of this test does not quote it whole.
    TIMEOUT = 'check.py: timed out' + ' after 1 s'

    def test_a_timeout_line_quoted_in_a_failure_is_a_failed_test(self):
        out, rc = unittest_output('self.assertIn("x", %r)' % self.TIMEOUT)
        self.assertNotEqual(rc, 0)
        self.assertTrue(self.TIMEOUT in out, 'the report quotes the line')
        self.assertEqual(oracle.classify(out, rc)[0], 'killed')

    def test_a_marker_outside_the_report_still_counts(self):
        out, rc = unittest_output('print(%r); self.fail("no")' % self.TIMEOUT)
        self.assertEqual(oracle.classify(out, rc)[0], 'invalid')
        out, rc = unittest_output('self.fail("[FAIL] build" + " linux-gcc")')
        self.assertEqual(oracle.classify(out, rc)[0], 'killed')
        out, rc = unittest_output('print("[FAIL] build" + " linux-gcc"); self.fail("no")')
        self.assertEqual(oracle.classify(out, rc)[0], 'invalid')


class Limit(unittest.TestCase):
    """A mutant's "cmd" limit: explicit ones as given, else scaled from the baseline."""

    def test_a_script_s_mutant_gets_a_multiple_of_its_baseline_with_a_floor(self):
        m = entry(file='tools/x.py', cmd='python3 -m unittest tools/tests/test_x.py')
        self.assertEqual(oracle.limit(m, None, 10.0), oracle.SCALE * 10 + 1)
        self.assertEqual(oracle.limit(m, None, 0.5), oracle.FLOOR)
        self.assertEqual(oracle.limit(m, None, 1000.0), oracle.DEFAULT_TIMEOUT)
        self.assertEqual(oracle.limit(entry(file='run.sh'), None, 10.0),
                         oracle.SCALE * 10 + 1)

    def test_an_explicit_limit_wins(self):
        m = entry(file='tools/x.py')
        self.assertEqual(oracle.limit(m, 7, 10.0), 7)
        self.assertEqual(oracle.limit(dict(m, timeout=3), 7, 10.0), 3)
        self.assertEqual(oracle.limit(dict(m, timeout=900), None, 10.0), 900)

    def test_no_baseline_or_not_a_script_keeps_the_default(self):
        self.assertEqual(oracle.limit(entry(file='tools/x.py'), None, None),
                         oracle.DEFAULT_TIMEOUT)
        self.assertEqual(oracle.limit(entry(file='a.cpp'), None, 10.0), oracle.DEFAULT_TIMEOUT)

    def test_a_command_that_builds_keeps_the_default(self):
        for cmd in ('tools/check.py test x_test', 'python3 tools/ci.sh inner x',
                    'cmake --build build', 'cd b && ctest -R x', 'make -C b',
                    'python3 tools/qemu_run.py boot'):
            self.assertEqual(oracle.limit(entry(file='tools/x.py', cmd=cmd), None, 1.0),
                             oracle.DEFAULT_TIMEOUT, cmd)
        # A word that only contains one is not a build (a tool's own test file).
        for cmd in ('python3 -m unittest tools/tests/test_check_lint.py',
                    'python3 tools/make_font.py --check'):
            self.assertEqual(oracle.limit(entry(file='tools/x.py', cmd=cmd), None, 1.0),
                             oracle.FLOOR, cmd)


if __name__ == '__main__':
    unittest.main()
