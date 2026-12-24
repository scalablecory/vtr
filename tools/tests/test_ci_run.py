"""tools/ci/run.py's command line and verdict. The tiers hold fixture stages that record that
they ran, so a command line that starts one shows; no real stage runs.
Mutations: tools/tests/ci_run_mutations.json."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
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


class LastLine(Runs):
    """The last line of a tier's output is the verdict, with the stages by name."""

    def last(self, *argv):
        status, out, err = self.main(*argv)
        self.assertEqual(err, '')
        return status, out.splitlines()[-1]

    def test_the_failed_stages_and_the_unfinished_ones_are_named(self):
        self.results = {'one': run.Result('FAIL', 'x', '/logs/ci-one.log', ['detail']),
                        'two': run.Result('left', 'y', '/logs/ci-two.log'),
                        'far': run.Result('FAIL')}
        status, line = self.last('last-line')
        self.assertEqual(status, 1)
        self.assertRegex(line, r'^ci: 2 stages failed: one, far; the tier FAILED: over its '
                               r'3600 s budget with 1 stages not finished: two; a later run '
                               r'redoes their work \(\d+ s of 3600 s, load ')
        self.results = {'two': run.Result('left')}
        status, line = self.last('outer')
        self.assertEqual(status, 3)
        self.assertRegex(line, r'^ci: the tier FAILED: over its 1200 s budget with 1 stages '
                               r'not finished: two; ')

    def test_stages_the_budget_does_not_reach_are_named(self):
        status, line = self.last('outer', '--budget', '1')
        self.assertEqual((status, self.started), (3, []))
        self.assertRegex(line, r'^ci: the tier FAILED: over its 1200 s budget with 2 stages '
                               r'not finished: one, two; ')

    def test_a_run_longer_than_the_tier_under_a_larger_budget_does_not_count(self):
        self.main('outer', '--budget', '99999')
        self.assertEqual(self.budgets[0], 99999)  # the GitHub jobs' cold runners need it
        run.RUN = 'long-run'
        self.assertEqual(run.record_run('outer', ['one'], 1300, 1200, [], []), 1300)
        runs = run.load_runs()
        self.assertNotIn('long-run', runs['completed'])
        self.assertEqual(runs['last']['outer']['state'], 'over budget')
        self.assertEqual(run.verdict([], [], None, 1200, 1300),
                         "every stage has passed at this tree; over the tier's 1200 s budget "
                         "(1300 s since the last completed run): a later run redoes this "
                         "one's work")
        run.RUN = 'quick-run'
        self.assertIsNone(run.record_run('outer', ['one'], 1199, 1200, [], []))
        self.assertIn('quick-run', run.load_runs()['completed'])

    def test_a_passing_tier_says_so_and_each_stage_names_its_log(self):
        self.results = {'one': run.Result('ok', '3 passed', '/logs/ci-one.log'),
                        'two': run.Result('clean', 'unchanged')}
        status, out, _ = self.main('outer')
        self.assertEqual(status, 0)
        lines = out.splitlines()
        self.assertEqual(lines[1:3], ['ci: [ok] one (0 s): 3 passed; log: /logs/ci-one.log',
                                      'ci: [ok] two (0 s): unchanged'])
        self.assertRegex(lines[-1], r'^ci: every stage has passed at this tree \(\d+ s of 1200 s, '
                                    r'load ')

    def test_a_selection_that_passes_is_not_the_whole_tier(self):
        _, line = self.last('outer', '--only', 'two')
        self.assertRegex(line, r'^ci: every stage selected has passed at this tree: two \(')


class OverBudget(Runs):
    """Stage `one` passes a ledger unit; `two` may be left at the deadline. A run the
    budget stopped is a failure, and the next run redoes its work rather than resume."""

    def setUp(self):
        super().setUp()
        self.executed = []  # the units stage one ran rather than found passed
        self.leave = True

        def one(dl, dry):
            ledger = run.Ledger('fixture')
            if ledger.done('unit', 'fp'):
                return 0 if dry else run.Result('clean', 'unchanged')
            if dry:
                return 1
            self.executed.append('unit')
            ledger.record('unit', 'fp')
            ledger.save()
            return run.Result('ok', '1 passed')

        def two(dl, dry):
            if dry:
                return 1 if self.leave else 0
            return run.Result('left', 'stopped') if self.leave else run.Result('ok')
        patch.dict(run.STAGES, {'one': one, 'two': two}).start()
        self.addCleanup(patch.stopall)

    def test_a_run_after_an_over_budget_one_redoes_its_work(self):
        status, out, _ = self.main('outer')
        self.assertEqual((status, self.executed), (3, ['unit']))
        self.assertIn('the tier FAILED: over its 1200 s budget', out.splitlines()[-1])
        status, out, _ = self.main('status', 'outer')
        self.assertEqual(status, 3)
        self.assertIn('ci: [todo] one: 1 units', out)  # the stopped run's pass does not count
        self.assertRegex(out, r'ci: last outer run \S+: \d+ s of its 1200 s budget, over budget; '
                              r'\d+ s in the runs since the last completed one')
        self.leave = False
        status, out, _ = self.main('outer')
        # The pass is this run's own: it ran the unit again.
        self.assertEqual((status, self.executed), (0, ['unit', 'unit']))
        self.assertIn('every stage has passed at this tree', out.splitlines()[-1])
        status, out, _ = self.main('status', 'outer')
        self.assertEqual(status, 0)
        self.assertIn('ci: [done] one', out)
        self.assertRegex(out, r'ci: last outer run \S+: \d+ s of its 1200 s budget, passed\n')
        # A completed run's pass counts for the next run.
        self.main('outer')
        self.assertEqual(self.executed, ['unit', 'unit'])

    def test_over_budget_runs_add_up_until_one_completes(self):
        self.main('outer')
        self.main('outer')
        runs = run.load_runs()
        self.assertEqual(runs['last']['outer']['state'], 'over budget')
        self.assertEqual(runs.get('completed', []), [])
        self.assertEqual(self.executed, ['unit', 'unit'])

    def test_an_entry_from_before_the_run_record_does_not_count(self):
        ledger = run.Ledger('fixture')
        ledger.data['unit'] = {'fp': 'fp', 'outcome': 'passed'}
        ledger.save()
        self.leave = False
        self.main('outer')
        self.assertEqual(self.executed, ['unit'])


class Inner(unittest.TestCase):
    """inner() on a fixture tree with one component of one test; every program it runs is
    faked: STATUS gives each step's (exit status, stopped at the deadline)."""

    def inner(self, budget=300, unformatted=False, **status):
        with tempfile.TemporaryDirectory() as root, contextlib.ExitStack() as stack:
            build, part = Path(root, 'build/linux-gcc'), Path(root, 'libraries/x/part')
            build.mkdir(parents=True)
            part.mkdir(parents=True)
            (build / 'build.ninja').write_text('')
            (build / 'vtr-manifest.json').write_text(json.dumps(
                [{'name': 'part', 'dir': str(part)}]))
            tests = {'backtraceGraph': {'nodes': [{'file': 0}],
                                        'files': [str(part / 'CMakeLists.txt')]},
                     'tests': [{'name': 'part_test', 'backtrace': 0,
                                'command': [str(build / 'part_test')]}]}

            def fake_run(cmd, **kwargs):
                said = {'ctest': json.dumps(tests), 'ninja': 'part_test: phony'}
                bad = cmd[0] == 'clang-format-20' and unformatted
                return subprocess.CompletedProcess(cmd, int(bad), said.get(cmd[0], ''), '')

            def fake_step(cmd, log, timeout, **kwargs):
                step = 'test' if cmd[0] == 'ctest' else \
                    'configure' if cmd[-1] == 'build.ninja' else 'build'
                return status.get(step, (0, False))

            for name, value in (('ROOT', root), ('STATE', root + '/state'),
                                ('LOGS', root + '/logs'), ('run_cmd', fake_step),
                                ('sources', lambda: ['libraries/x/part/a.cpp'])):
                stack.enter_context(patch.object(run, name, value))
            stack.enter_context(patch.object(run.subprocess, 'run', fake_run))
            out = stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            code = run.inner(['part'], budget)
            return code, out.getvalue().splitlines()[-1].replace(root, '')

    def test_every_way_it_ends_has_a_last_line_naming_the_steps(self):
        for given, code, said in (
                ({}, 0, r'passed'),
                ({'unformatted': True}, 1, r'failed: format'),
                ({'build': (1, False)}, 1, r'failed: build'),
                ({'build': (None, True)}, 1, r'unfinished: build'),
                ({'test': (8, False)}, 1, r'failed: test'),
                ({'test': (8, False), 'unformatted': True}, 1, r'failed: format, test'),
                ({'test': (8, False), 'budget': 5}, 3, r'unfinished: test'),
                ({'build': (1, False), 'unformatted': True}, 1, r'failed: format, build')):
            status, line = self.inner(**given)
            self.assertEqual(status, code, given)
            self.assertRegex(line, r'^ci: inner part %s \(\d+ s\); log: /logs/ci-inner\.log$'
                             % said)


if __name__ == '__main__':
    unittest.main()
