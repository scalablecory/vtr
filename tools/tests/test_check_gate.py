"""tools/check.py gate: `--only STEP[,STEP]` runs only the named steps, and the standalone
step is skipped when no CMake file it reads changed since main's merge base (`--standalone`
forces it). The steps themselves are replaced by fakes: nothing builds."""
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

TREE = {
    'libraries/core/a/CMakeLists.txt':
        'vtr_library(NAME a KIND portable SOURCES src/a.cpp DEPS b vtr::core)\n'
        'vtr_test(NAME a_test SOURCES tests/a_test.cpp DEPS a e TIMEOUT 60)\n',
    'libraries/core/a/src/a.cpp': 'int a;\n',
    'libraries/core/a/tests/extra.cmake': '# test helpers\n',
    'libraries/core/b/CMakeLists.txt': 'vtr_require(c)\nvtr_library(NAME b KIND portable)\n',
    'libraries/core/c/CMakeLists.txt': 'vtr_library(NAME c KIND portable HEADER_ONLY)\n',
    'libraries/core/core/CMakeLists.txt': 'vtr_library(NAME core KIND portable)\n',
    'libraries/core/d/CMakeLists.txt': 'vtr_library(NAME d KIND portable)\n',
    'libraries/core/e/CMakeLists.txt': 'vtr_library(NAME e KIND portable)\n',
    'cmake/vtr.cmake': '# helpers\n',
}


class Fixture(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = self.dir.name
        for path, text in TREE.items():
            self.write(path, text)

    def tearDown(self):
        self.dir.cleanup()

    def write(self, path, text):
        p = Path(self.root, path)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def git(self, *args):
        subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', *args],
                       cwd=self.root, capture_output=True, text=True, check=True)


class Steps(unittest.TestCase):
    def test_every_step_by_default_and_the_named_ones_with_only(self):
        self.assertEqual(check.gate_steps(None), set(check.GATE_STEPS))
        self.assertEqual(check.gate_steps('tests,standalone'), {'tests', 'standalone'})

    def test_an_unknown_step_is_refused(self):
        with self.assertRaisesRegex(ValueError, 'unknown gate step build'):
            check.gate_steps('tests,build')
        with self.assertRaises(ValueError):
            check.gate_steps(',')


class StandaloneInputs(Fixture):
    def test_deps_lists_and_requires_are_read(self):
        self.assertEqual(check.cmake_dep_names('libraries/core/a', self.root),
                         {'b', 'core', 'a', 'e'})
        self.assertEqual(check.cmake_dep_names('libraries/core/b', self.root), {'c'})

    def test_required_components_count_transitively(self):
        self.assertEqual(check.standalone_inputs('libraries/core/a', self.root),
                         {'libraries/core/' + n for n in ('a', 'b', 'c', 'core', 'e')})

    def test_only_cmake_files_it_reads_are_changes(self):
        changed = {'libraries/core/a/src/a.cpp', 'libraries/core/d/CMakeLists.txt',
                   'libraries/core/b/README.md'}
        self.assertEqual(check.standalone_changed('libraries/core/a', changed, self.root), [])
        for f in ('libraries/core/c/CMakeLists.txt', 'libraries/core/a/tests/extra.cmake',
                  'cmake/vtr.cmake', 'cmake/registry.json'):
            self.assertEqual(
                check.standalone_changed('libraries/core/a', changed | {f}, self.root), [f])


class Skip(Fixture):
    def setUp(self):
        super().setUp()
        self.git('init', '-q', '-b', 'main')
        self.git('add', '-A')
        self.git('commit', '-q', '-m', 'base')
        self.git('checkout', '-q', '-b', 'work')

    def test_skipped_when_only_sources_changed(self):
        self.write('libraries/core/a/src/a.cpp', 'int a = 1;\n')
        self.git('commit', '-q', '-am', 'source')
        self.assertIn("no CMake file it reads changed since main's merge base",
                      check.standalone_skip('libraries/core/a', False, self.root))
        self.assertIsNone(check.standalone_skip('libraries/core/a', True, self.root))

    def test_runs_when_a_cmake_file_changed_committed_or_not(self):
        self.write('libraries/core/c/CMakeLists.txt', '# changed\n')
        self.assertIsNone(check.standalone_skip('libraries/core/a', False, self.root))
        self.git('commit', '-q', '-am', 'cmake')
        self.assertIsNone(check.standalone_skip('libraries/core/a', False, self.root))

    def test_runs_when_a_new_cmake_file_is_untracked(self):
        self.write('libraries/core/a/tests/new.cmake', '\n')
        self.assertIsNone(check.standalone_skip('libraries/core/a', False, self.root))

    def test_runs_when_there_is_no_main(self):
        self.git('branch', '-q', '-m', 'main', 'trunk')
        self.assertIsNone(check.standalone_skip('libraries/core/a', False, self.root))


class Gate(unittest.TestCase):
    """cmd_gate and gate_component with every step a fake."""

    def run_gate(self, **kw):
        args = argparse.Namespace(component='tcp', presets=None, base=None, no_fix=True,
                                  only=None, standalone=False)
        vars(args).update(kw)
        out = io.StringIO()
        with patch.object(check, 'component_dir', return_value='libraries/net/tcp'), \
                patch.object(check, 'cmd_lint', return_value=0) as lint, \
                patch.object(check, 'gate_script', return_value=True) as script, \
                patch.object(check, 'gate_component', return_value=True) as comp, \
                patch.object(check, 'hosted_components', return_value=[]), \
                patch.object(check, 'build', return_value=True) as build, \
                contextlib.redirect_stdout(out):
            result = check.cmd_gate(args)
        return result, out.getvalue(), lint, script, comp, build

    def test_only_runs_the_named_steps(self):
        result, out, lint, script, comp, build = self.run_gate(only='tests,release')
        self.assertEqual(result, 0, out)
        lint.assert_not_called()
        script.assert_not_called()  # deps
        build.assert_not_called()  # the link probe
        self.assertEqual(comp.call_args.args[3], {'tests', 'release'})
        self.assertIn('gate tcp: the steps tests, release passed (only these ran', out)
        self.assertNotIn('all steps passed', out)

    def test_naming_standalone_forces_it(self):
        comp = self.run_gate(only='standalone')[4]
        self.assertTrue(comp.call_args.args[4])
        comp = self.run_gate()[4]
        self.assertFalse(comp.call_args.args[4])
        comp = self.run_gate(standalone=True)[4]
        self.assertTrue(comp.call_args.args[4])

    def test_a_whole_gate_runs_every_step(self):
        result, out, lint, script, comp, build = self.run_gate()
        self.assertEqual(result, 0, out)
        lint.assert_called_once()
        script.assert_called_once()
        self.assertEqual(build.call_count, 5)
        self.assertIn('gate tcp: all steps passed', out)

    def test_an_unknown_step_fails_before_any_step(self):
        result, out, lint, script, comp, build = self.run_gate(only='tset')
        self.assertEqual(result, 1)
        self.assertIn('unknown gate step tset', out)
        lint.assert_not_called()
        comp.assert_not_called()


class HeaderSet(unittest.TestCase):
    """A header set (cmake/registry.json's header_sets) gates through its covering
    component's tests, on the hosted presets, with its own release check."""

    def test_the_gate_finds_it_in_the_registry(self):
        args = argparse.Namespace(component='hs', presets=None, base=None, no_fix=True,
                                  only='tests', standalone=False)
        out = io.StringIO()
        sets = {'hs': ('platforms/hs', 'app')}
        with patch.object(check, 'component_dir', return_value=None), \
                patch.object(check.registry, 'header_set', side_effect=sets.get), \
                patch.object(check, 'gate_component', return_value=True) as comp, \
                contextlib.redirect_stdout(out):
            self.assertEqual(check.cmd_gate(args), 0, out.getvalue())
            self.assertEqual(comp.call_args.args[:2], ('hs', 'platforms/hs'))
            args.component = 'nothing'
            self.assertEqual(check.cmd_gate(args), 1)
        self.assertIn("no component 'nothing'", out.getvalue())

    def test_its_tests_are_the_covering_components_on_the_hosted_presets(self):
        out = io.StringIO()
        with patch.object(check.registry, 'header_set', return_value=('platforms/hs', 'app')), \
                patch.object(check, 'gate_tests_on', return_value=True) as tests, \
                patch.object(check, 'gate_script', return_value=True) as script, \
                patch.object(check, 'ensure_configured', return_value=True), \
                contextlib.redirect_stdout(out):
            self.assertTrue(check.gate_component('hs', 'platforms/hs', None,
                                                 {'tests', 'release', 'standalone'}))
        self.assertEqual([c.args for c in tests.call_args_list],
                         [('linux-gcc', 'app'), ('linux-clang', 'app')])
        # Its own release check; no standalone build (it has no CMakeLists.txt).
        self.assertEqual([c.args[0] for c in script.call_args_list], ['release hs'])
        self.assertIn('--only', script.call_args.args[1])
        self.assertEqual(script.call_args.args[1][-1], 'hs')


class Standalone(unittest.TestCase):
    def run_component(self, skip, steps=('standalone',)):
        out = io.StringIO()
        with patch.object(check, 'standalone_skip', return_value=skip), \
                patch.object(check, 'gate_script', return_value=True) as script, \
                patch.object(check, 'ensure_configured', return_value=True), \
                contextlib.redirect_stdout(out):
            ok = check.gate_component('tcp', 'libraries/net/tcp', None, set(steps))
        return ok, out.getvalue(), script

    def test_a_skipped_standalone_step_builds_nothing(self):
        ok, out, script = self.run_component('no CMake file it reads changed')
        self.assertTrue(ok)
        script.assert_not_called()
        self.assertIn('[skip] standalone tcp: no CMake file it reads changed', out)

    def test_a_standalone_step_that_runs_configures_builds_and_tests(self):
        ok, out, script = self.run_component(None)
        self.assertTrue(ok)
        self.assertEqual([c.args[0] for c in script.call_args_list],
                         ['standalone configure tcp', 'standalone build tcp',
                          'standalone tests tcp'])

    def test_a_windows_component_builds_its_own_library_with_the_windows_toolchain(self):
        steps = check.standalone_steps('a-b', 'hal/windows/a-b', 'b')
        self.assertEqual([label for label, _ in steps], ['configure', 'build'])
        configure, build = [cmd for _, cmd in steps]
        self.assertTrue(any(a.startswith('-DCMAKE_TOOLCHAIN_FILE=')
                            and a.endswith('windows-x86_64.cmake') for a in configure))
        self.assertFalse(any('g++' in a for a in configure))
        self.assertEqual(build[-2:], ['--target', 'vtr_a_b'])

    def test_any_other_component_builds_everything_with_gcc(self):
        steps = dict(check.standalone_steps('uring', 'hal/linux/uring', 'b'))
        self.assertIn('-DCMAKE_CXX_COMPILER=/usr/bin/g++-14', steps['configure'])
        self.assertEqual(steps['build'], ['cmake', '--build', 'b'])
        self.assertIn('ctest', steps['tests'])

    def test_the_standalone_tests_leave_out_the_interop_runner_and_the_lab(self):
        tests = dict(check.standalone_steps('quic', 'libraries/net/quic', 'b'))['tests']
        self.assertEqual(tests[tests.index('-LE') + 1], '^(netns|qemu|interop-runner)$')

    def test_steps_left_out_do_not_run(self):
        ok, out, script = self.run_component(None, steps=('release',))
        self.assertEqual([c.args[0] for c in script.call_args_list], ['release tcp'])


if __name__ == '__main__':
    unittest.main()
