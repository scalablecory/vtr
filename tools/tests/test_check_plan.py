"""check.py `test --plan` (the build steps each test needs, from `ninja -n` on a build
directory of the test's own) and `lint`'s Python checks on the changed `.py` files.
Mutations: tools/tests/check_mutations.json."""
import argparse
import contextlib
import io
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check  # noqa: E402

NINJA = '''rule cc
  command = touch $out
build a.o: cc a.c
build b.o: cc b.c
build t1: cc a.o
build t2: cc a.o b.o
build other: cc
'''


@unittest.skipUnless(shutil.which('ninja'), 'ninja is not installed')
class Plan(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.build = self.dir.name
        Path(self.build, 'build.ninja').write_text(NINJA)
        for f in ('a.c', 'b.c'):
            Path(self.build, f).write_text('')

    def plan(self, per_test):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = check.print_plan(self.build, per_test)
        return code, out.getvalue()

    def test_steps_per_test_and_for_all_of_them(self):
        code, out = self.plan({'t1_test': {'t1'}, 't2_test': {'t2'}})
        self.assertEqual(code, 0, out)
        self.assertEqual(out, 'plan t1_test: 2 steps (t1)\n'
                              'plan t2_test: 3 steps (t2)\n'
                              'plan: 4 steps for all 2 tests\n')  # a.o counted once

    def test_a_test_without_targets_plans_the_whole_tree(self):
        code, out = self.plan({'script_test': None, 't1_test': {'t1'}})
        self.assertIn('plan script_test: 5 steps (the whole tree)\n', out)
        self.assertIn('plan: 5 steps for all 2 tests\n', out)

    def test_one_test_has_no_total_and_one_step_is_singular(self):
        code, out = self.plan({'o_test': {'other'}})
        self.assertEqual(out, 'plan o_test: 1 step (other)\n')

    def test_test_plan_builds_and_runs_nothing(self):
        root = self.dir.name
        build = os.path.join(root, 'build', 'linux-gcc')
        os.makedirs(build)
        shutil.move(os.path.join(self.build, 'build.ninja'), build)
        for f in ('a.c', 'b.c'):
            shutil.move(os.path.join(self.build, f), build)
        args = argparse.Namespace(preset='linux-gcc', test='t2', filter=None, plan=True,
                                  like=None, component_set=None)
        tests = {'t2': ([os.path.join(build, 't2')], {})}
        with patch.object(check, 'ROOT', root), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'test_names', return_value=list(tests)), \
                patch.object(check, 'find_tests', return_value=tests), \
                patch.object(check, 'build', side_effect=AssertionError('built')), \
                patch.object(check, 'run_one_test', side_effect=AssertionError('ran')), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(check.cmd_test(args), 0)
        self.assertEqual(out.getvalue(), 'plan t2: 3 steps (t2)\n')
        self.assertFalse(os.path.exists(os.path.join(build, 'a.o')))

    def test_an_option_of_a_run_is_refused_by_name(self):
        for more, said in ((['--repeat', '5'], '--repeat'), (['--show', 'x'], '--show'),
                           (['--yes'], '--yes'), (['-j', '2', '-k'], '--jobs, --keep-going'),
                           (['--repeat', '5', '--load', '3', '--before', 'd', '--timeout', '9'],
                            '--repeat, --load, --before, --timeout')):
            out = io.StringIO()
            with patch.object(sys, 'argv', ['check.py', 'test', '--plan', 't2', *more]), \
                    patch.object(check, 'test_preset', side_effect=AssertionError('planned')), \
                    contextlib.redirect_stdout(out):
                self.assertEqual(check.main(), check.DID_NOT_RUN)
            self.assertEqual(out.getvalue(), '[FAIL] --plan builds and runs nothing, so it does '
                             'not go with %s\n' % said)

    def test_a_failing_dry_run_fails(self):
        code, out = self.plan({'x_test': {'no_such_target'}})
        self.assertEqual(code, 1)
        self.assertIn('[FAIL] plan x_test: ninja -n failed: ', out)
        self.assertNotIn('for all', out)


class PythonLint(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        for p in (patch.object(check, 'ROOT', self.dir.name),
                  patch.object(check, 'LOGS', os.path.join(self.dir.name, 'logs'))):
            p.start()
            self.addCleanup(p.stop)

    def lint(self, files):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            ok = check.lint_python(files)
        return ok, out.getvalue()

    def test_a_changed_python_file_is_checked(self):
        Path(self.dir.name, 'a.py').write_text('import os\n')
        ok, out = self.lint(['a.py', 'gone.py'])
        self.assertFalse(ok)
        self.assertIn('[FAIL] python checks (1 files)', out)
        self.assertIn('    a.py:1: imports os, which it does not use\n', out)
        Path(self.dir.name, 'a.py').write_text('import os\nprint(os.sep)\n')
        ok, out = self.lint(['a.py'])
        self.assertTrue(ok, out)
        self.assertIn('[ok] python checks (1 files)', out)

    def test_no_python_file_prints_nothing(self):
        self.assertEqual(self.lint(['gone.py']), (True, ''))

    def test_cmd_lint_runs_it_on_the_python_files_it_picked(self):
        Path(self.dir.name, 'a.py').write_text('import os\n')
        Path(self.dir.name, 'notes.md').touch()
        args = argparse.Namespace(base=None, changed=None, files=['a.py', 'notes.md'],
                                  all=False, fix=False, format_only=True)
        with patch.object(check, 'check_touched_specs', return_value=True), \
                patch.object(check, 'touched_specs', return_value=[]), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(check.cmd_lint(args), 1)
        self.assertIn('a.py:1: imports os', out.getvalue())


if __name__ == '__main__':
    unittest.main()
