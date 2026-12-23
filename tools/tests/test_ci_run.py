"""tools/ci/run.py's command line and verdict. The tiers hold fixture stages that record that
they ran, so a command line that starts one shows; no real stage runs.
Mutations: tools/tests/ci_run_mutations.json."""
import contextlib
import importlib.util
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location('ci_run_subject', ROOT / 'tools/ci/run.py')
run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(run)


class Runs(unittest.TestCase):
    """main() over tiers of fixture stages: `started` names what a command line started."""

    def setUp(self):
        self.addCleanup(setattr, run.scope, 'CURRENT', run.scope.CURRENT)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.started, self.budgets = [], []
        self.results = {}  # stage: the Result it returns (default: ok)

        def stage(name):
            def fn(dl, dry):
                self.started.append(('dry ' if dry else '') + name)
                self.budgets.append(round(dl.left()))
                return 0 if dry else self.results.get(name, run.Result('ok'))
            return fn

        for p in (patch.object(run, 'ROOT', self.tmp.name),
                  patch.object(run, 'STATE', self.tmp.name + '/state'),
                  patch.object(run, 'LOGS', self.tmp.name + '/logs'),
                  patch.object(run, 'STAGES', {n: stage(n) for n in ('one', 'two', 'far')}),
                  patch.object(run, 'TIERS', {'outer': (['one', 'two'], 1200),
                                              'last-line': (['one', 'two', 'far'], 3600)}),
                  patch.object(run, 'inner', self.record('inner')),
                  patch.object(run, 'run_ctest', self.record('ctest'))):
            p.start()
            self.addCleanup(p.stop)

    def record(self, name):
        def fn(*args):
            self.started.append((name,) + args)
            return 0
        return fn

    def main(self, *argv):
        """(exit status, stdout, stderr) of `run.py ARGV`."""
        out, err = io.StringIO(), io.StringIO()
        with patch.object(sys, 'argv', ['run.py'] + list(argv)), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                status = run.main()
            except SystemExit as e:
                status = e.code or 0
        return status, out.getvalue(), err.getvalue()


class CommandLine(Runs):
    def test_help_in_any_position_prints_the_usage_and_starts_nothing(self):
        for argv in (['--help'], ['-h'], ['outer', '--help'], ['last-line', '--help'],
                     ['status', '--help'], ['inner', '--help'], ['ctest', '--help'],
                     ['outer', '--only', 'one', '--help'], ['--scope', 'm5', '--help']):
            status, out, _ = self.main(*argv)
            self.assertEqual((status, self.started), (0, []), argv)
            self.assertIn('usage: run.py inner COMPONENT', out)

    def test_what_it_does_not_know_is_refused_before_any_stage(self):
        for argv, why in (
                (['--bogus'], '--bogus'), (['outer', '--bogus'], '--bogus'),
                (['status', '--bogus'], '--bogus'), (['inner', 'x', '--bogus'], '--bogus'),
                (['ctest', 'x', '--budget', '5'], '--budget'),
                (['inner', 'x', '--only', 'one'], '--only'),
                (['outer', '--bud', '5'], '--bud'),  # no abbreviations
                (['nightly'], 'nightly'), (['status', 'nightly'], 'nightly'),
                (['outer', 'one'], 'one'), (['status', 'outer', 'one'], 'one'),
                (['outer', '--budget'], '--budget'), (['outer', '--budget', 'x'], '--budget'),
                (['inner'], 'component'), (['ctest'], 'preset')):
            status, _, err = self.main(*argv)
            self.assertEqual((status, self.started), (2, []), argv)
            self.assertIn(why, err.splitlines()[-1], argv)
            self.assertIn('usage: run.py inner COMPONENT', err)

    def test_an_unknown_stage_does_not_pass_as_an_empty_tier(self):
        for argv in (['outer', '--only', 'oen'], ['outer', '--only', 'one,far'],
                     ['status', 'outer', '--only', 'oen'], ['outer', '--only', '']):
            status, _, err = self.main(*argv)
            self.assertEqual((status, self.started), (2, []), argv)
            self.assertIn('in outer: one, two', err)

    def test_what_it_knows_runs_as_before(self):
        for argv, started, budget in (
                ([], ['one', 'two'], 1200), (['outer'], ['one', 'two'], 1200),
                (['--only', 'two'], ['two'], 1200),
                (['--budget', '70', 'last-line'], ['one', 'two', 'far'], 70),
                (['last-line', '--only', 'far,one'], ['one', 'far'], 3600),
                (['status'], ['dry one', 'dry two', 'dry far'], 0),
                (['status', '--only', 'far'], ['dry far'], 0),
                (['status', 'outer', '--scope', 'm5'], ['dry one', 'dry two'], 0)):
            self.started.clear()
            self.budgets.clear()
            status, _, err = self.main(*argv)
            self.assertEqual((status, self.started), (0, started), (argv, err))
            self.assertEqual(self.budgets[0], budget, argv)
        self.started.clear()
        self.main('inner', 'tcp,udp')
        self.main('inner', 'tcp', '--budget', '40')
        self.main('ctest', 'linux-gcc')
        self.assertEqual(self.started, [('inner', ['tcp', 'udp'], 300),
                                        ('inner', ['tcp'], 40), ('ctest', 'linux-gcc')])


if __name__ == '__main__':
    unittest.main()
