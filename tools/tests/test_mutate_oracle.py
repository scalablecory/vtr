"""tools/mutate/oracle.py: an expected survivor's verdict, `--quiet`'s lines, the run's
summary, and the verdict on a unittest oracle's output."""
import contextlib
import importlib
import importlib.util
import io
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import types
import unittest
import unittest.mock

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


class Environment(unittest.TestCase):
    def test_no_mutant_is_judged_by_one_seed_of_a_search(self):
        with unittest.mock.patch.dict(os.environ, VTR_SEED='7', VTR_SEEDS='7-9', KEPT='yes'):
            env = oracle.oracle_env()
        self.assertEqual((env.get('VTR_SEED'), env.get('VTR_SEEDS'), env['KEPT']),
                         (None, None, 'yes'))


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


class Signals(unittest.TestCase):
    """An oracle that SIGTERM or SIGKILL ended says nothing of the test."""

    def test_a_signal_from_outside_is_no_kill(self):
        for number, name in ((signal.SIGKILL, 'SIGKILL'), (signal.SIGTERM, 'SIGTERM')):
            for cmd in ('kill -%d $$' % number,  # the shell itself, and a program under it
                        '%s -c "import os; os.kill(os.getpid(), %d)"; exit $?' % (
                            sys.executable, number)):
                p = oracle.contain.run(cmd, 60)
                got, why = oracle.classify(p.stdout + p.stderr, p.returncode)
                self.assertEqual(got, 'invalid', cmd)
                self.assertTrue(why.startswith(name + ' ended the test'), why)

    def test_a_crash_of_the_test_s_own_is_a_kill(self):
        for number in (signal.SIGSEGV, signal.SIGABRT):
            p = oracle.contain.run('kill -%d $$' % number, 60)
            self.assertEqual(oracle.classify('', p.returncode)[0], 'killed')

    def test_check_py_s_line_for_a_test_that_it_ran_is_read(self):
        line = '[FAIL] test p x (1.0 s)\n    check.py: the test was ended by SIGTERM, not by ' \
               'a failed check\n'
        for by_check in (True, False):
            got, why = oracle.classify(line, 1, by_check)
            self.assertEqual(got, 'invalid')
            self.assertTrue(why.startswith('SIGTERM ended the test'), why)

    def test_a_run_past_its_limit_says_so_and_not_the_signal(self):
        out, status = oracle.run_oracle({'cmd': 'sleep 30'}, 'p', None, 0.1, '/')
        got, why = oracle.classify(out, status)
        self.assertEqual(got, 'invalid')
        self.assertIn('timed' + ' out', why)


class Failures(unittest.TestCase):
    """What a verdict that is no pass says beyond its word."""

    def judge(self, m, out, status, logs=(), **kw):
        """(the lines printed, the arguments of the book's add) for an oracle's run."""
        with tempfile.TemporaryDirectory() as d:
            Path(d, m['file']).write_text(m['from'])
            os.makedirs(os.path.join(d, 'build', 'logs'))
            for name, text, age in logs:
                path = Path(d, 'build', 'logs', name)
                path.write_text(text)
                os.utime(path, (time.time() + age,) * 2)
            book = unittest.mock.Mock()
            with unittest.mock.patch.object(oracle, 'run_oracle', return_value=(out, status)), \
                    contextlib.redirect_stdout(io.StringIO()) as printed:
                oracle.mutate(m, 'p', oracle.apply.Tree(d), book=book, **kw)
        return printed.getvalue().splitlines(), book.add.call_args.args

    def test_a_mutant_that_did_not_build_shows_the_first_error(self):
        built = '[%s] build p (3.0 s)\n' % 'FAIL'
        for out, want in (
                (built + '    In file included from b.cpp:1:\n    a.hpp:3: error: no x\n'
                 '    a.hpp:4: error: no y\n    log: build/logs/p-build.log\n',
                 ': a.hpp:3: error: no x'),
                (built + '    ninja: stopped\n', ': ninja: stopped'),
                ('mutate: [%s] build: the mutant does not compile: bad (f, line 1)\n' % 'FAIL',
                 ': bad (f, line 1)'), (built, '')):
            lines, args = self.judge(entry(), out, 1)
            self.assertEqual(lines, ['[INVALID] a.txt: w: the mutant did not build' + want])
            self.assertEqual(args[1:3], ('invalid', 'the mutant did not build' + want))

    def test_a_ctest_survivor_s_output_is_read_from_its_log(self):
        m = {'file': 'f', 'from': 'a', 'to': 'b', 'test': 'x,y', 'preset': 'q', 'why': 'w'}
        logs = [('q-test-x.log', 'of x\n', 1), ('q-test-y.log', 'an earlier run\n', -100),
                ('p-test-x.log', 'another preset\n', 1)]
        lines, args = self.judge(m, '[ok] test\n', 0, logs, show=True)
        self.assertEqual(lines[1:], ['    | [ok] test', '    | of x'])
        self.assertEqual((args[1], args[4]), ('survived', '[ok] test\nof x\n'))


class SkipsHere(unittest.TestCase):
    """The baseline of an oracle that skips on this machine: no failure, and no pass."""

    def test_its_reason_is_the_test_s_own_words(self):
        for out, want in (
                ('[FAIL] test p x: SKIPPED (whole or in part), not passed (1.0 s)\n'
                 '    16: SKIP: no curl with HTTP/3 \n', 'no curl with HTTP/3'),
                ('    skipped: exfatprogs is missing\n    SKIPPED: a case\n',
                 'exfatprogs is missing'),
                ('    SKIPPED: a case\n', '')):
            self.assertEqual(oracle.skip_reason(out), want)

    def test_only_an_oracle_that_skips_is_set_apart(self):
        unit = '%s\n---\nRan 2 tests in 0.0s\n\n%s\n'
        for out, status, seen, bad in (
                ('[FAIL] test p x: SKIP' + 'PED\n', 1, 'skips', 0),
                (unit % ('ss', 'OK (skipped=2)'), 0, 'skips', 0),
                (unit % ('s.', 'OK (skipped=1)'), 0, 'survived', 0),
                ('---\nNO TESTS' + ' RAN\n', 5, 'invalid', 1), ('no\n', 1, 'killed', 1)):
            got = {}
            with unittest.mock.patch.object(oracle, 'run_oracle', return_value=(out, status)), \
                    contextlib.redirect_stdout(io.StringIO()) as printed:
                # No message may quote `out`: a mutation run reads this test's failure.
                self.assertEqual(oracle.baseline([entry()], 'p', None, '/', got), bad)
            self.assertEqual(list(got.values()), [seen])
            self.assertEqual('1 oracle(s), %d fail' % bad in printed.getvalue(), True)
            self.assertEqual(', 1 skip here' in printed.getvalue(), seen == 'skips')


class CheckPy(unittest.TestCase):
    """check.py as the oracle: only a test that ran and failed kills a mutant."""

    def check(self, *args):
        p = subprocess.run([sys.executable, str(TOOLS / 'check.py')] + list(args),
                           capture_output=True, text=True, timeout=60)
        return p.stdout + p.stderr, p.returncode

    def test_a_refusal_or_wrong_usage_is_no_verdict(self):
        for args in (['test', '--load', '2', 'x_test'], ['test', '--no-such-option', 'x_test'],
                     ['build', '-p', 'no-such-preset']):
            out, rc = self.check(*args)
            self.assertEqual(rc, 2, out)
            self.assertEqual(oracle.classify(out, rc, by_check=True)[0], 'invalid', out)
        # The refusal, also when a "cmd" runs check.py; other commands may use 2 as they like.
        self.assertEqual(oracle.classify(out, rc)[0], 'invalid', out)
        self.assertEqual(oracle.classify('no\n', 2)[0], 'killed')

    def test_a_crash_of_check_py_is_no_verdict(self):
        self.assertEqual(oracle.classify('Traceback ...\nKeyError\n', 1, by_check=True)[0],
                         'invalid')

    def test_a_failed_test_is(self):
        self.assertEqual(oracle.classify('[ok] build p x\n[FAIL] test p x (1.0 s)\n', 1,
                                         by_check=True)[0], 'killed')

    def test_both_the_baseline_and_a_mutant_s_run_know_who_ran_the_oracle(self):
        patched = unittest.mock.patch.object
        tree = types.SimpleNamespace(root='/r')
        for m, want in (({'test': 'x_test'}, 'invalid'), ({'cmd': 'x'}, 'killed')):
            m.update(file='a.txt', why='w')
            seen = {}
            with patched(oracle, 'run_oracle', return_value=('usage: ...\n', 2)), \
                    patched(oracle.apply, 'label_of', return_value='#0'), \
                    patched(oracle.apply, 'with_mutant',
                            side_effect=lambda m, tree, run: (run('a.txt'), '')), \
                    contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(oracle.mutate(m, 'p', tree), want)
                self.assertEqual(oracle.baseline([m], 'p', None, '/r', seen), 1)
            self.assertEqual(list(seen.values()), [want])

    def test_the_oracle_may_build_the_whole_tree(self):
        with unittest.mock.patch.object(oracle.contain, 'run') as run:
            run.return_value = subprocess.CompletedProcess([], 0, '', '')
            oracle.run_oracle({'test': 'x_test', 'filter': 'case'}, 'p', None, 9, '/r')
        self.assertEqual(run.call_args.args[0][1:], [
            '/r/tools/check.py', 'test', '--full', '-p', 'p', 'x_test', 'case'])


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
