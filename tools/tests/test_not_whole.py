"""That what ctest calls passed and did not judge everything is no pass: for check.py (`outcome`,
the tests that it chooses), for the history of runs and for run.py's stages. ctest is the real
one, over small programs of the test's own. Mutations: tools/tests/check_mutations.json."""
import contextlib
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402
import known_skips  # noqa: E402
from ci.history import fingerprint, record  # noqa: E402

LONG = 'i=0; while [ $i -lt 400 ]; do echo "a line of a test that says much"; i=$((i+1)); done; '
# {test: (what its shell does, whether all of it ran)}; each ends with 0.
TESTS = {
    'whole': ('echo "3 test(s), 0 failed"', True),
    'whole_but_talks_of_skips': (
        'echo "skipped: 0 of 4 lines"; echo "h2spec: 9 tests, 9 passed, 0 skipped, 0 failed"; '
        'echo "note: SKIPPED: no"; echo "OK"', True),
    'harness': ('echo "SKIPPED: a case"; echo "3 test(s), 0 failed, 1 skipped"', False),
    'harness_says_much': (
        LONG + 'echo "SKIPPED: a case"; ' + LONG + 'echo "3 test(s), 0 failed, 1 skipped"', False),
    'script_case': ('echo "SKIPPED: a case"; echo "SKIP: the computer is busy"', False),
    'script': ('echo "SKIP: no curl"', False),
    'python': ('echo "Ran 3 tests in 0.1s"; echo; echo "OK (skipped=1)"', False),
    'python_expected': ('echo "OK (expected failures=1, skipped=1)"', False),
}


@unittest.skipUnless(shutil.which('ctest'), 'needs ctest')
class RealCtest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        lines = ['add_test([=[%s]=] "/bin/sh" "-c" [=[%s]=])' % (n, sh)
                 for n, (sh, _) in TESTS.items()]
        lines += ['add_test(off "/bin/sh" "-c" "exit 1")',
                  'set_tests_properties(off PROPERTIES DISABLED TRUE)']
        (self.dir / 'CTestTestfile.cmake').write_text('\n'.join(lines) + '\n')

    def ctest(self, *args):
        p = subprocess.run(['ctest', *args], cwd=self.dir, text=True, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT)
        self.assertEqual(p.returncode, 0, p.stdout)  # which is what made them passes
        return p.stdout

    def test_what_check_py_says_of_one_test(self):
        for name, (_, whole) in TESTS.items():
            out = self.ctest('-R', '^%s$' % name, '-V')
            self.assertEqual(check.outcome(0, out, False), 'ok' if whole else 'skip', name)
        self.assertEqual(check.outcome(0, self.ctest('-R', '^off$', '-V'), False), 'skip')
        self.assertEqual(check.outcome(0, self.ctest('-R', '^gone$', '-V'), False), 'fail')

    def test_what_the_history_of_runs_gets_of_a_stage(self):
        junit = str(self.dir / 'junit.xml')
        self.ctest('--output-junit', junit, *known_skips.JUNIT_OUTPUT)
        self.assertEqual({n: o for n, o, _ in record.junit_cases(junit)}, {
            'off': 'skipped', **{n: 'passed' if whole else 'skipped'
                                 for n, (_, whole) in TESTS.items()}})

    def test_a_disabled_test_is_none_that_is_chosen(self):
        run = subprocess.run

        def here(cmd, cwd=None, **kw):
            return run([a for a in cmd if a not in ('--preset', 'p')], cwd=self.dir, **kw)
        with patch.object(check.subprocess, 'run', here), \
                patch.object(check, 'component_dir', return_value='x'), \
                patch.object(check, 'presets_with', return_value=['p', 'q']), \
                patch.object(check, 'component_test_names', lambda p, n, d, known: known), \
                contextlib.redirect_stdout(io.StringIO()) as said:
            self.assertEqual(sorted(check.test_names('p')), sorted(TESTS))
            left = {}
            check.component_tests('p', 'x', left_out=left)
            self.assertEqual(sorted(left), sorted(TESTS))  # they have no label
            self.assertEqual(check.sort_absent(['p'], ['off']), ([], ['off']))
            check.tell_unknown(['p'], 'off')
            with open(self.dir / 'CTestTestfile.cmake', 'a') as f:
                f.write('set_tests_properties(whole PROPERTIES LABELS "a;build-target:off")\n')
            check.tell_unknown(['p'], 'off')
        line = '[FAIL] off is disabled in its CMake file: ctest never runs it'
        self.assertEqual(said.getvalue().splitlines(),
                         [line, line + '; its program is run by whole'])
        data = json.loads(self.ctest('--show-only=json-v1'))
        tests = fingerprint.Tests(str(self.dir), 'p', frozenset(), None, data=data)
        self.assertEqual(sorted(tests.names()), sorted(TESTS))


class Reasons(unittest.TestCase):
    def test_a_python_test_that_only_sums_up_its_skips_is_one_of_a_gate_s(self):
        out = '    Start 3: a_test\n3: OK (skipped=1)\n    Start 4: b_test\n4: OK\n'
        self.assertEqual(known_skips.skipped(out), {'a_test': []})


if __name__ == '__main__':
    unittest.main()
