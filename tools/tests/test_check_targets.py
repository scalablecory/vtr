"""Script integration tests must not force unrelated whole-tree builds."""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check
import gate
import gate_fakes

gate.deps_passed.passed = lambda root: None  # not what ran in this checkout


class ScriptBuildTargets(unittest.TestCase):
    def run_plan(self, infos):
        args = argparse.Namespace(preset='linux-asan', test=','.join(infos), filter=None)
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed', return_value=True), \
                patch.object(check, 'test_names', return_value=list(infos)), \
                patch.object(check, 'find_tests', return_value=infos), \
                patch.object(check, 'planned_steps', return_value=3), \
                patch.object(check, 'build', return_value=True) as build, \
                patch.object(check.test_jobs, 'jobs', return_value=1), \
                patch.object(check, 'run_one_test', return_value=0), \
                contextlib.redirect_stdout(io.StringIO()):
            result = check.cmd_test(args)
        return result, build

    def test_script_builds_declared_app_without_whole_tree(self):
        result, build = self.run_plan({'cli': (
            ['/usr/bin/python3', 'cli_test.py', 'app'],
            {'LABELS': ['build-target:contour_wav']})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', ['contour_wav'])

    def test_mixed_binary_and_script_preserve_all_prerequisites(self):
        exe = str(Path(check.ROOT) / 'build/linux-asan/wav_test')
        result, build = self.run_plan({'unit': ([exe], {}), 'cli': (
            ['/usr/bin/python3', 'cli_test.py'],
            {'LABELS': ['build-target:contour_wav', 'build-target:helper']})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', ['contour_wav', 'helper', 'wav_test'])

    def test_a_program_run_by_an_emulator_builds_the_program(self):
        exe = str(Path(check.ROOT) / 'build/linux-asan/m1_sim')
        result, build = self.run_plan({'m1_sim_accept': (
            ['/usr/bin/qemu-aarch64', '-L', '/usr/aarch64-linux-gnu', exe, 'a case'], {})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', ['m1_sim'])

    def test_legacy_script_still_builds_whole_tree(self):
        result, build = self.run_plan({'qemu': (['qemu_run.py', '--image', 'app.img'], {})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', [])

    def test_build_nothing_runs_with_no_build(self):
        result, build = self.run_plan({'refused': (
            ['/usr/bin/g++-14', '-fsyntax-only', 'x.cpp'], {'LABELS': ['build-nothing']})})
        self.assertEqual(result, 0)
        build.assert_not_called()

    def test_build_nothing_plans_no_steps(self):
        args = argparse.Namespace(preset='linux-asan', test='refused', filter=None, plan=True)
        info = (['/usr/bin/g++-14', 'x.cpp'], {'LABELS': 'm1;build-nothing'})
        with patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'refreshed', return_value=True), \
                patch.object(check, 'test_names', return_value=['refused']), \
                patch.object(check, 'find_tests', return_value={'refused': info}), \
                patch.object(check.subprocess, 'run') as run, \
                contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(check.cmd_test(args), 0)
        run.assert_not_called()
        self.assertEqual(out.getvalue().strip(), 'plan refused: 0 steps (nothing)')

    def test_invalid_label_refuses_before_build(self):
        result, build = self.run_plan({'cli': (['python3', 'test.py'],
                                               {'LABELS': ['build-target:']})})
        self.assertEqual(result, 1)
        build.assert_not_called()

    def test_sibling_build_directory_is_not_a_native_target(self):
        directory = str(Path(check.ROOT) / 'build/linux-asan')
        self.assertIsNone(check.test_build_targets([directory + '-other/foreign'], {}, directory))

    def test_negative_control_detects_old_whole_tree_fallback(self):
        with patch.object(check, 'test_build_targets', return_value=None):
            with self.assertRaises(AssertionError):
                self.test_script_builds_declared_app_without_whole_tree()


class FreshTree(unittest.TestCase):
    """ctest gives no command for a test whose executable does not exist yet: the target
    comes from its build-target label, else from CTestTestfile.cmake."""

    def test_a_labelled_binary_test_builds_its_target_alone(self):
        result, build = ScriptBuildTargets.run_plan(self, {'core_test': (
            [], {'LABELS': ['build-target:core_test']})})
        self.assertEqual(result, 0)
        build.assert_called_once_with('linux-asan', ['core_test'])

    def test_the_command_comes_from_the_ctest_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            sub = Path(tmp) / 'vtr/web-app'
            sub.mkdir(parents=True)
            (sub / 'CTestTestfile.cmake').write_text(
                'add_test([=[m1_sim]=] "%s/m1_sim" "clean")\n'
                'add_test("m1_sim_week" "%s/m1_sim" "seven virtual days")\n' % (sub, sub))
            self.assertEqual(check.ctest_file_command(tmp, 'm1_sim_week'), [str(sub / 'm1_sim')])
            self.assertEqual(check.ctest_file_command(tmp, 'm1_sim'), [str(sub / 'm1_sim')])
            self.assertEqual(check.ctest_file_command(tmp, 'm1_sim_we'), [])
            self.assertEqual(check.test_build_targets(
                check.ctest_file_command(tmp, 'm1_sim_week'), {}, tmp), {'m1_sim'})

    def test_a_list_of_tests_is_looked_up_with_one_listing(self):
        # A test whose program is not there yet has no command in ctest's answer.
        listing = json.dumps({'tests': [
            {'name': 'm1_sim_week', 'properties': []}, {'name': 'm1_sim', 'properties': []},
            {'name': 'other', 'command': ['/b/other'], 'properties': []},
            {'name': 'cli', 'command': ['/b/cli'], 'properties': [
                {'name': 'TIMEOUT', 'value': 5}]}]})
        done = subprocess.CompletedProcess([], 0, listing, '')
        with patch.object(check.subprocess, 'run', return_value=done) as run, \
                patch.object(check, 'ctest_file_commands', return_value={
                    'm1_sim_week': ['/b/m1_sim'], 'm1_sim': ['/b/m1_sim']}) as files, \
                patch.object(check, 'configure') as configure:
            self.assertEqual(check.find_tests('linux-gcc', ['cli', 'm1_sim_week', 'm1_sim']), {
                'm1_sim_week': (['/b/m1_sim'], {}), 'm1_sim': (['/b/m1_sim'], {}),
                'cli': (['/b/cli'], {'TIMEOUT': 5})})
        run.assert_called_once()
        files.assert_called_once()
        configure.assert_not_called()


class TidyBuildsNothing(unittest.TestCase):
    """clang-tidy reads the compile database; lint regenerates it and builds no target."""

    def test_tidy_regenerates_the_build_files_only(self):
        args = argparse.Namespace(files=['libraries/core/core/src/a.cpp'], all=False,
                                  base=None, fix=False, format_only=False)
        with patch.object(check, 'run', return_value=(0, '', 0.0)), \
                patch.object(check, 'lint_source', return_value=True), \
                patch.object(check, 'named_sources', side_effect=lambda f: f), \
                patch.object(check, 'tidy_units', side_effect=lambda f: f), \
                patch.object(check, 'ensure_configured', return_value=True), \
                patch.object(check, 'run_parallel', return_value=(0, '', 0.0)), \
                patch.object(check, 'build', return_value=True) as build, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(check.cmd_lint(args), 0)
        build.assert_called_once_with('linux-clang', ['build.ninja'])


class GateRunsDepsFirst(gate_fakes.Alone):
    """`check.py gate` runs `ci.sh deps` before any configure or build and stops when it
    fails (a stale check once failed five gates at their end, after every build)."""

    def run_gate(self, deps_ok):
        args = argparse.Namespace(component='core', presets='linux-gcc', base='main',
                                  no_fix=True)
        labels = []

        def script(label, cmd, timeout=3600):
            labels.append(label)
            return deps_ok if label == 'deps' else True
        out = io.StringIO()
        with patch.object(check, 'cmd_lint', return_value=0), \
                patch.object(check, 'component_dir', return_value='libraries/core/core'), \
                patch.object(gate, 'gate_script', side_effect=script), \
                patch.object(check, 'ensure_configured', return_value=False) as configure, \
                patch.object(check, 'hosted_components', return_value=set()), \
                patch.object(check, 'drop_foreign_cache'), \
                patch.object(check, 'build', return_value=True) as build, \
                contextlib.redirect_stdout(out):
            result = gate.cmd_gate(args)
        return result, labels, configure, build, out.getvalue()

    def test_a_failing_deps_stops_the_gate_before_any_build(self):
        result, labels, configure, build, out = self.run_gate(False)
        self.assertEqual(result, 1)
        self.assertEqual(labels, ['deps'])
        configure.assert_not_called()
        build.assert_not_called()
        self.assertIn('FAILED at deps', out)

    def test_a_passing_deps_runs_first_and_the_gate_goes_on(self):
        result, labels, configure, build, _ = self.run_gate(True)
        self.assertEqual(labels[0], 'deps')
        self.assertEqual(labels.count('deps'), 1)
        configure.assert_called()
        # The preset could not be configured here: that stops it (test_gate_progress.py).
        build.assert_not_called()
        self.assertEqual(result, 1)


class GateBinary(unittest.TestCase):
    PREFIX = '/b/vtr/core/'

    def test_the_first_binary_under_the_component(self):
        self.assertEqual(check.gate_binary(['/b/vtr/core/core_test', '/b/vtr/core/x.img'], {},
                                           self.PREFIX), '/b/vtr/core/core_test')

    def test_a_library_or_object_read_is_not_the_binary(self):
        command = ['/usr/bin/python3', 'footprint.py', '/b/vtr/core/d/probe.cpp.o',
                   '/b/vtr/core/libvtr_core.a']
        props = {'LABELS': ['footprint', 'build-target:core_raise_probe']}
        self.assertEqual(check.gate_binary(command, props, self.PREFIX),
                         '/b/vtr/core/core_raise_probe')
        self.assertIsNone(check.gate_binary(command, {}, self.PREFIX))

    def test_a_device_tree_is_not_the_binary(self):
        # Another component's image, booted with this component's tree.
        command = ['/usr/bin/python3', 'qemu_run.py', '--image', '/b/vtr/other/app.img',
                   '--dtb', '/b/vtr/core/board.dtb']
        props = {'LABELS': ['qemu', 'build-target:app', 'build-target:board_dtb']}
        self.assertEqual(check.gate_binary(command, props, self.PREFIX), '/b/vtr/core/app')
        self.assertIsNone(check.gate_binary(command, {'LABELS': ['qemu']}, self.PREFIX))

    def test_a_command_naming_nothing_of_the_component_is_not_its_test(self):
        props = {'LABELS': ['build-target:other']}
        self.assertIsNone(check.gate_binary(['/usr/bin/python3', 'x.py'], props, self.PREFIX))


class NothingBuilt(unittest.TestCase):
    """What a gate builds first of a component whose programs ctest does not know yet."""

    def first(self, targets):
        test = {'name': 'a_test', 'properties': [
            {'name': 'WORKING_DIRECTORY', 'value': os.path.join(check.ROOT, 'build/p/vtr/a')}]}
        listed = subprocess.CompletedProcess([], 0, json.dumps({'tests': [test]}), '')
        with patch.object(check.subprocess, 'run', return_value=listed), \
                patch.object(check, 'component_dir', return_value=None), \
                patch.object(check, 'ctest_file_commands', return_value={}), \
                patch.object(check.gate_reach, 'of_directory', return_value=targets), \
                patch.object(check, 'build', return_value=False) as build:
            self.assertEqual(check.component_tests('p', 'a'), ([], False))
        return build.call_args.args

    def test_its_own_targets_and_not_those_of_the_components_below_it(self):
        self.assertEqual(self.first(['vtr/a/a_test']), ('p', ['vtr/a/a_test']))
        self.assertEqual(self.first([]), ('p', ['vtr/a/all']))  # ninja does not tell


class GateSeveral(gate_fakes.Alone):
    """`check.py gate A,B`: lint, deps and the freestanding link probe once, each
    component's own steps for each, and a verdict per component."""

    DIRS = {'core': 'libraries/core/core', 'tcp': 'libraries/net/tcp', 'm1': 'platforms/m1'}

    def run_gate(self, names, verdicts=None):
        args = argparse.Namespace(component=names, presets='linux-gcc', base='main',
                                  no_fix=True)
        labels = []

        def script(label, cmd, timeout=3600):
            labels.append(label)
            return True
        patches = [patch.object(check, 'cmd_lint', return_value=0),
                   patch.object(check, 'component_dir', side_effect=self.DIRS.get),
                   patch.object(gate, 'gate_script', side_effect=script),
                   patch.object(check, 'ensure_configured', return_value=True),
                   patch.object(check, 'hosted_components', return_value=set()),
                   patch.object(check, 'drop_foreign_cache'),
                   patch.object(check, 'run', return_value=(0, '', 0.0)),
                   patch.object(check, 'component_tests', return_value=([], True)),
                   patch.object(check, 'build', return_value=True),
                   # The standalone step runs as if a CMake file changed.
                   patch.object(gate, 'standalone_skip', return_value=None)]
        if verdicts is not None:
            patches.append(patch.object(gate, 'gate_component',
                                        side_effect=lambda n, *_, **__: verdicts[n]))
        out = io.StringIO()
        with contextlib.ExitStack() as stack:
            mocks = [stack.enter_context(p) for p in patches]
            stack.enter_context(contextlib.redirect_stdout(out))
            result = gate.cmd_gate(args)
        return result, labels, mocks[0], mocks[8], out.getvalue()

    def test_shared_steps_run_once_and_each_component_has_its_own(self):
        result, labels, lint, build, out = self.run_gate('core,tcp,m1')
        lint.assert_called_once()
        self.assertEqual(labels.count('deps'), 1)
        # The release check of each is precheck's, once for all.
        self.assertEqual([l for l in labels if l.startswith('release')], [])
        self.assertIn('standalone configure tcp', labels)
        # One call for both probes per freestanding preset that precheck left, not one per
        # component, and none for one probe alone.
        self.assertEqual([c.args for c in build.call_args_list if 'probe' in str(c.args[1])],
                         [(p, ['vtr_freestanding_probe', 'freestanding_link_probe']) for p in
                          ('kvm-x86_64', 'qemu-aarch64', 'qemu-aarch64-kernel')])
        self.assertIn('[FAIL] gate linux-gcc tcp: it has no test there', out)

    def test_a_verdict_per_component_and_one_failure_fails_all(self):
        result, _, _, _, out = self.run_gate('core,tcp', {'core': True, 'tcp': False})
        self.assertEqual(result, 1)
        self.assertIn('gate core: its steps passed', out)
        self.assertIn('gate tcp: FAILED', out)
        self.assertTrue(out.rstrip().endswith('gate core,tcp: FAILED'))
        result, _, _, _, out = self.run_gate('core,tcp', {'core': True, 'tcp': True})
        self.assertEqual(result, 0, out)
        self.assertIn('gate core,tcp: all steps passed', out)

    def test_an_unknown_component_stops_before_anything_runs(self):
        result, labels, lint, _, out = self.run_gate('core,nosuch')
        self.assertEqual(result, 1)
        self.assertIn("no component 'nosuch'", out)
        lint.assert_not_called()
        self.assertEqual(labels, [])

    def test_no_probe_without_a_portable_component(self):
        result, _, _, build, out = self.run_gate('m1', {'m1': True})
        self.assertEqual(result, 0, out)
        self.assertFalse([c for c in build.call_args_list if 'probe' in str(c.args[1])])
        self.assertIn('[skip] freestanding link probe', out)


if __name__ == '__main__':
    unittest.main()
